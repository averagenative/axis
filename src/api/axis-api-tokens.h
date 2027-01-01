/*
 * axis-api-tokens.h - the API's tokens, as the daemon knows them: by their
 * hashes only
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * (add-automation-api, slice A1, task 1.2; design.md section 1.)  An API
 * token is "axisapi_" and 43 characters of URL-safe base64 (32 random
 * bytes), shown once to the administrator who made it on the page "API
 * access" and never again.  What is kept, here and in the api_token table,
 * is the SHA-256 of the whole text.  The API's gate (api/axis-api.h) asks
 * this store on every request, and nothing else in the daemon does: an API
 * token opens the API and nothing more.
 *
 *  - The presented token is hashed, and the hash compared with every known
 *    token's in time that does not depend on where, or whether, it matches.
 *  - A revoked token matches nothing from the moment axis_api_tokens_revoke()
 *    returns, which every revocation calls before it writes to the database.
 *  - A token whose time has passed is told apart (%AXIS_API_TOKEN_EXPIRED),
 *    so that the gate answers "token-expired" and does not count it as a
 *    wrong token.
 *  - At most %AXIS_API_TOKENS_MAX_ACTIVE are active at once, counted with
 *    the insert under a lock.
 *  - A token acts as its maker: the store keeps the maker's account, which
 *    the gate checks again on every request, and revokes every token of an
 *    account that is disabled, demoted or deleted
 *    (axis_api_tokens_revoke_maker(), in that change's transaction).
 *
 * It is a class of its own beside the workers' and the portal's tokens: a
 * worker's or a portal's token is not found here, and an API token is not
 * found there.
 *
 * Loaded once from the database at start-up; changed afterwards only by the
 * daemon itself.  Thread-safe.
 */

#ifndef AXIS_API_TOKENS_H
#define AXIS_API_TOKENS_H

#include <glib.h>

#include "api/axis-api-ops.h"
#include "db/axis-db-conn.h"
#include "db/axis-db-pool.h"

G_BEGIN_DECLS

#define AXIS_API_TOKENS_MAX_ACTIVE 16
#define AXIS_API_TOKEN_PREFIX      "axisapi_"
/* The prefix and AXIS_TOKEN_LEN characters. */
#define AXIS_API_TOKEN_TEXT_LEN    (8 + 43)
#define AXIS_API_TOKEN_NAME_MAX    32

/* The expiries the form offers, in days; 0 is "Never". */
#define AXIS_API_TOKEN_DAYS_DEFAULT 90

typedef struct _AxisApiTokens AxisApiTokens;

typedef enum
{
	AXIS_API_TOKEN_NONE,		/* not a well-formed API token, or not known */
	AXIS_API_TOKEN_VALID,
	AXIS_API_TOKEN_EXPIRED,		/* known and not revoked, but its time is over */
	AXIS_API_TOKEN_REVOKED
} AxisApiTokenMatch;

/* Why a token was revoked: the words the api_token table keeps. */
typedef enum
{
	AXIS_API_REVOKED_BY_HAND,
	AXIS_API_REVOKED_MAKER_DISABLED,
	AXIS_API_REVOKED_MAKER_DEMOTED,
	AXIS_API_REVOKED_MAKER_DELETED,
	AXIS_API_REVOKED_SEEN_IN_ADDRESS
} AxisApiRevokeReason;

const gchar *
axis_api_revoke_reason_to_string(AxisApiRevokeReason reason);

/* What the gate learns of a valid token. */
typedef struct
{
	gint64    id;
	gchar    *name;
	AxisApiScope scope;	/* read, act, replace (which has act) or add (axis_api_scope_allows()) */
	gint64    maker_id;	/* 0 when the account is gone */
	gchar    *maker_name;
} AxisApiTokenInfo;

void
axis_api_token_info_clear(AxisApiTokenInfo *info);

G_DEFINE_AUTO_CLEANUP_CLEAR_FUNC(AxisApiTokenInfo, axis_api_token_info_clear)

/**
 * axis_api_token_is_wellformed:
 * @text: (nullable): anything
 *
 * Returns: %TRUE if @text is exactly the prefix and %AXIS_TOKEN_LEN
 *   characters of URL-safe base64
 */
gboolean
axis_api_token_is_wellformed(const gchar *text);

/**
 * axis_api_token_name_valid:
 *
 * Returns: %TRUE for 1 to %AXIS_API_TOKEN_NAME_MAX characters of a-z, 0-9
 *   and '-', starting with a letter
 */
gboolean
axis_api_token_name_valid(const gchar *name);

AxisApiTokens *
axis_api_tokens_new(void);

void
axis_api_tokens_free(AxisApiTokens *self);

G_DEFINE_AUTOPTR_CLEANUP_FUNC(AxisApiTokens, axis_api_tokens_free)

/* Every token of the api_token table, revoked ones included. */
gboolean
axis_api_tokens_load(
	AxisApiTokens  *self,
	AxisDbConn     *conn,
	GError        **error
);

/**
 * axis_api_tokens_put:
 * @expires_us: when it ends, in real time (g_get_real_time()); 0: never
 *
 * Adds a token (or replaces the one of that id).
 */
void
axis_api_tokens_put(
	AxisApiTokens *self,
	gint64         id,
	const gchar   *token_hash,
	const gchar   *name,
	AxisApiScope   scope,
	gint64         maker_id,
	const gchar   *maker_name,
	gint64         expires_us,
	gboolean       revoked
);

/* From now on the token matches nothing. */
void
axis_api_tokens_revoke(
	AxisApiTokens *self,
	gint64         id
);

/**
 * axis_api_tokens_revoke_text:
 * @token: a text that may be a token (found in a request's address)
 *
 * Revokes in memory, at once, the token that @token is, when it is one that
 * is not revoked yet; the caller then writes the revocation with
 * axis_api_tokens_revoke_stored().
 *
 * Returns: the token's id, or 0 when @token is no such token
 */
gint64
axis_api_tokens_revoke_text(
	AxisApiTokens *self,
	const gchar   *token
);

/* How many tokens are not revoked (expired ones included). */
guint
axis_api_tokens_count_active(AxisApiTokens *self);

/**
 * axis_api_tokens_lookup:
 * @token: what was presented (any text)
 * @now_us: real time
 * @info: (out) (optional): for %AXIS_API_TOKEN_VALID, what the gate needs;
 *   clear it with axis_api_token_info_clear()
 *
 * Returns: whether @token is a valid API token, an expired one, a revoked
 *   one, or none at all
 */
AxisApiTokenMatch
axis_api_tokens_lookup(
	AxisApiTokens    *self,
	const gchar      *token,
	gint64            now_us,
	AxisApiTokenInfo *info
);

/**
 * axis_api_tokens_note_use:
 * @address: the address the request came from
 * @now_us: monotonic time
 *
 * Remembers that the token @id was used now, from @address.
 *
 * Returns: %TRUE when that should be written to the database: at most once a
 *   minute for a token
 */
gboolean
axis_api_tokens_note_use(
	AxisApiTokens *self,
	gint64         id,
	const gchar   *address,
	gint64         now_us
);

/* ── With the database (the page "API access", the gate's workers, the
 *    accounts' changes) ── */

#define AXIS_API_TOKENS_ERROR (axis_api_tokens_error_quark())

typedef enum
{
	AXIS_API_TOKENS_ERROR_FULL,		/* as many tokens are active as may be */
	AXIS_API_TOKENS_ERROR_NAME,		/* a name outside the alphabet */
	AXIS_API_TOKENS_ERROR_NAME_TAKEN,	/* an active token has that name */
	AXIS_API_TOKENS_ERROR_NOT_FOUND,
	AXIS_API_TOKENS_ERROR_NOT_YOURS		/* not the maker's, and not an administrator */
} AxisApiTokensError;

GQuark
axis_api_tokens_error_quark(void);

/**
 * axis_api_tokens_create:
 * @maker_id: the administrator who makes it
 * @maker_name: their username
 * @name: the token's name (axis_api_token_name_valid())
 * @scope: read, act ("Read and act"), replace ("Read, act and replace
 *   originals") or add ("Read and add titles")
 * @days: its life in days; 0: it does not end
 * @token: (out) (transfer full): the token, to show once; free it with
 *   axis_secret_free().  Only its hash is stored
 * @id: (out): its row
 *
 * Makes a token: stored, then known to @self.  Fails with
 * %AXIS_API_TOKENS_ERROR_FULL while %AXIS_API_TOKENS_MAX_ACTIVE are active,
 * and with %AXIS_API_TOKENS_ERROR_NAME_TAKEN when an active token has @name
 * (both counted with the insert, under a lock).  Blocks.
 */
gboolean
axis_api_tokens_create(
	AxisApiTokens  *self,
	AxisDbPool     *pool,
	gint64          maker_id,
	const gchar    *maker_name,
	const gchar    *name,
	AxisApiScope    scope,
	guint           days,
	gchar         **token,
	gint64         *id,
	GError        **error
);

/**
 * axis_api_tokens_revoke_stored:
 * @by: who revokes it (a username)
 * @changed: (out): it was active until now
 *
 * Revokes the token @id: in @self first, so that the very next request with
 * it is refused, then in the database.  Blocks.
 */
gboolean
axis_api_tokens_revoke_stored(
	AxisApiTokens        *self,
	AxisDbPool           *pool,
	gint64                id,
	const gchar          *by,
	AxisApiRevokeReason   reason,
	gboolean             *changed,
	GError              **error
);

/**
 * axis_api_tokens_revoke_all_of:
 * @maker_id: the account
 * @by: who revokes them
 * @count: (out) (optional): how many were active
 *
 * "Revoke all of mine": every active token of @maker_id, in memory first.
 * Blocks.
 */
gboolean
axis_api_tokens_revoke_all_of(
	AxisApiTokens  *self,
	AxisDbPool     *pool,
	gint64          maker_id,
	const gchar    *by,
	guint          *count,
	GError        **error
);

/**
 * axis_api_tokens_revoke_maker:
 * @conn: a connection inside the transaction that disables, demotes or
 *   deletes the account
 *
 * Revokes every active token of @maker_id, in memory first, then with
 * @conn, so that the revocation and the account's change are one: called by
 * the accounts' store before it changes the account (web/axis-user-store.h).
 * Blocks.
 */
gboolean
axis_api_tokens_revoke_maker(
	AxisApiTokens        *self,
	AxisDbConn           *conn,
	gint64                maker_id,
	const gchar          *by,
	AxisApiRevokeReason   reason,
	GError              **error
);

/**
 * axis_api_tokens_revoke_seen:
 * @token: a valid API token's text, found in a request's address
 * @id: (out) (optional): the token it was, 0 for none
 *
 * Revokes @token as seen in an address, when it is one of the active
 * tokens: in memory first, then in the database.  Nothing happens for a text
 * that is no token's.  Blocks.
 */
gboolean
axis_api_tokens_revoke_seen(
	AxisApiTokens  *self,
	AxisDbPool     *pool,
	const gchar    *token,
	gint64         *id,
	GError        **error
);

/**
 * axis_api_tokens_write_use:
 *
 * Writes "last used" of the token @id, after axis_api_tokens_note_use()
 * said to.  Blocks.
 */
gboolean
axis_api_tokens_write_use(
	AxisDbPool   *pool,
	gint64        id,
	const gchar  *address,
	GError      **error
);

/* A token as the page "API access" shows it. */
typedef struct
{
	gint64    id;
	gchar    *name;
	AxisApiScope scope;
	gint64    maker_id;		/* 0 when the account is gone */
	gchar    *maker_name;
	gint64    created_s;		/* Unix time */
	gint64    expires_s;		/* 0: never */
	gint64    revoked_s;		/* 0: active */
	gchar    *revoked_by;
	gchar    *revoked_reason;	/* a word of axis_api_revoke_reason_to_string() */
	gint64    last_used_s;		/* 0: never */
	gchar    *last_address;
	gint64    calls_today;		/* acting calls of the last 24 hours */
} AxisApiTokenRow;

void
axis_api_token_row_free(AxisApiTokenRow *row);

G_DEFINE_AUTOPTR_CLEANUP_FUNC(AxisApiTokenRow, axis_api_token_row_free)

/**
 * axis_api_tokens_list:
 *
 * Returns: (transfer full) (element-type AxisApiTokenRow): every token,
 *   active ones first, newest first; revoked ones of the last 90 days after
 *   them.  Blocks.
 */
GPtrArray *
axis_api_tokens_list(
	AxisDbPool  *pool,
	GError     **error
);

/* One acting call of a token, as the page lists it. */
typedef struct
{
	gchar  *operation;
	gchar  *target;		/* nullable */
	gchar  *outcome;	/* nullable: still running */
	gint64  started_s;
} AxisApiTokenUse;

void
axis_api_token_use_free(AxisApiTokenUse *use);

/**
 * axis_api_tokens_uses:
 *
 * Returns: (transfer full) (element-type AxisApiTokenUse): the token's last
 *   50 acting calls, newest first.  Blocks.
 */
GPtrArray *
axis_api_tokens_uses(
	AxisDbPool  *pool,
	gint64       id,
	GError     **error
);

G_END_DECLS

#endif /* AXIS_API_TOKENS_H */
