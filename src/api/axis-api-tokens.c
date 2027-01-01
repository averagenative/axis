/*
 * axis-api-tokens.c - the API's tokens, by their hashes only
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */

#include "api/axis-api-tokens.h"

#include <string.h>

#include "web/axis-secret.h"
#include "web/axis-web-auth-input.h"

/* A token's use is written down at most this often. */
#define NOTE_EVERY_US (G_GINT64_CONSTANT(60) * G_USEC_PER_SEC)

typedef struct
{
	gint64    id;
	gchar    *hash;
	gchar    *name;
	AxisApiScope scope;
	gint64    maker_id;
	gchar    *maker_name;
	gint64    expires_us;	/* real time; 0: never */
	gboolean  revoked;
	gint64    noted_us;	/* when its use was last written down (monotonic); 0: never */
	gchar    *address;	/* where it was last used from */
} Entry;

/* A token's widest scope, as an integer of AxisApiScope, from its scopes. */
/* A token that is active: neither revoked nor ended.  An ended token keeps
 * no place among the 16; it keeps its name until it is revoked, as the
 * unique index api_token_active_name_idx holds names of unrevoked tokens. */
#define ACTIVE "(revoked_at IS NULL AND (expires_at IS NULL OR expires_at > now()))"

G_STATIC_ASSERT(AXIS_API_SCOPE_READ == 0 && AXIS_API_SCOPE_ACT == 1 && AXIS_API_SCOPE_REPLACE == 2 &&
	AXIS_API_SCOPE_ADD == 3);
#define SCOPE_OF(column) "(CASE WHEN 'add' = ANY (" column ") THEN 3 WHEN 'replace' = ANY (" column ") THEN 2 WHEN 'act' = " \
	"ANY (" column ") THEN 1 ELSE 0 END)"

struct _AxisApiTokens
{
	GMutex     lock;
	GPtrArray *entries;	/* (lock) of Entry */
};

static const gchar *const reasons[] = {
	"by-hand", "maker-disabled", "maker-demoted", "maker-deleted", "seen-in-address"
};

const gchar *
axis_api_revoke_reason_to_string(AxisApiRevokeReason reason)
{
	if ((guint)reason >= G_N_ELEMENTS(reasons))
		return "by-hand";
	return reasons[reason];
}

void
axis_api_token_info_clear(AxisApiTokenInfo *info)
{
	if (info == NULL)
		return;
	g_clear_pointer(&info->name, g_free);
	g_clear_pointer(&info->maker_name, g_free);
	info->id = 0;
	info->maker_id = 0;
	info->scope = AXIS_API_SCOPE_READ;
}

gboolean
axis_api_token_is_wellformed(const gchar *text)
{
	if (text == NULL || strncmp(text, AXIS_API_TOKEN_PREFIX, strlen(AXIS_API_TOKEN_PREFIX)) != 0)
		return FALSE;
	return axis_auth_token_is_wellformed(text + strlen(AXIS_API_TOKEN_PREFIX), AXIS_TOKEN_LEN);
}

gboolean
axis_api_token_name_valid(const gchar *name)
{
	gsize i;
	gsize length;

	if (name == NULL)
		return FALSE;
	length = strlen(name);
	if (length < 1 || length > AXIS_API_TOKEN_NAME_MAX || !g_ascii_islower(name[0]))
		return FALSE;
	for (i = 0; i < length; i++) {
		if (!g_ascii_islower(name[i]) && !g_ascii_isdigit(name[i]) && name[i] != '-')
			return FALSE;
	}
	return TRUE;
}

static void
entry_free(gpointer data)
{
	Entry *entry = data;

	g_free(entry->hash);
	g_free(entry->name);
	g_free(entry->maker_name);
	g_free(entry->address);
	g_free(entry);
}

AxisApiTokens *
axis_api_tokens_new(void)
{
	AxisApiTokens *self = g_new0(AxisApiTokens, 1);

	g_mutex_init(&self->lock);
	self->entries = g_ptr_array_new_with_free_func(entry_free);
	return self;
}

void
axis_api_tokens_free(AxisApiTokens *self)
{
	if (self == NULL)
		return;
	g_ptr_array_unref(self->entries);
	g_mutex_clear(&self->lock);
	g_free(self);
}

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
){
	Entry *entry;
	guint i;

	g_return_if_fail(self != NULL && token_hash != NULL && name != NULL);

	g_mutex_lock(&self->lock);
	for (i = 0; i < self->entries->len; i++) {
		entry = g_ptr_array_index(self->entries, i);
		if (entry->id == id) {
			g_ptr_array_remove_index(self->entries, i);
			break;
		}
	}
	entry = g_new0(Entry, 1);
	entry->id = id;
	entry->hash = g_strdup(token_hash);
	entry->name = g_strdup(name);
	entry->scope = scope;
	entry->maker_id = maker_id;
	entry->maker_name = g_strdup(maker_name != NULL ? maker_name : "");
	entry->expires_us = expires_us;
	entry->revoked = revoked;
	g_ptr_array_add(self->entries, entry);
	g_mutex_unlock(&self->lock);
}

void
axis_api_tokens_revoke(
	AxisApiTokens *self,
	gint64         id
){
	guint i;

	g_return_if_fail(self != NULL);

	g_mutex_lock(&self->lock);
	for (i = 0; i < self->entries->len; i++) {
		Entry *entry = g_ptr_array_index(self->entries, i);

		if (entry->id == id)
			entry->revoked = TRUE;
	}
	g_mutex_unlock(&self->lock);
}

/* Revokes every token of @maker_id in memory; the ids it revoked. */
static GArray *
revoke_maker_in_memory(
	AxisApiTokens *self,
	gint64         maker_id
){
	GArray *ids = g_array_new(FALSE, FALSE, sizeof(gint64));
	guint i;

	g_mutex_lock(&self->lock);
	for (i = 0; i < self->entries->len; i++) {
		Entry *entry = g_ptr_array_index(self->entries, i);

		if (entry->maker_id == maker_id && maker_id != 0 && !entry->revoked) {
			entry->revoked = TRUE;
			g_array_append_val(ids, entry->id);
		}
	}
	g_mutex_unlock(&self->lock);
	return ids;
}

gint64
axis_api_tokens_revoke_text(
	AxisApiTokens *self,
	const gchar   *token
){
	g_autofree gchar *hash = NULL;
	Entry *found = NULL;
	gint64 id = 0;
	guint i;

	g_return_val_if_fail(self != NULL, 0);

	if (!axis_api_token_is_wellformed(token))
		return 0;
	hash = axis_token_hash(token);
	g_mutex_lock(&self->lock);
	for (i = 0; i < self->entries->len; i++) {
		Entry *entry = g_ptr_array_index(self->entries, i);

		if (axis_secret_equal(hash, entry->hash) && found == NULL)
			found = entry;
	}
	if (found != NULL && !found->revoked) {
		found->revoked = TRUE;
		id = found->id;
	}
	g_mutex_unlock(&self->lock);
	return id;
}

guint
axis_api_tokens_count_active(AxisApiTokens *self)
{
	guint n = 0;
	guint i;

	g_return_val_if_fail(self != NULL, 0);

	g_mutex_lock(&self->lock);
	for (i = 0; i < self->entries->len; i++) {
		if (!((const Entry *)g_ptr_array_index(self->entries, i))->revoked)
			n++;
	}
	g_mutex_unlock(&self->lock);
	return n;
}

AxisApiTokenMatch
axis_api_tokens_lookup(
	AxisApiTokens    *self,
	const gchar      *token,
	gint64            now_us,
	AxisApiTokenInfo *info
){
	g_autofree gchar *hash = NULL;
	const Entry *found = NULL;
	AxisApiTokenMatch match;
	guint i;

	if (info != NULL)
		memset(info, 0, sizeof(*info));
	g_return_val_if_fail(self != NULL, AXIS_API_TOKEN_NONE);

	if (!axis_api_token_is_wellformed(token))
		return AXIS_API_TOKEN_NONE;
	hash = axis_token_hash(token);

	g_mutex_lock(&self->lock);
	/* Every entry is compared, in constant time each, so that the time
	 * taken says nothing of which (if any) matched. */
	for (i = 0; i < self->entries->len; i++) {
		const Entry *entry = g_ptr_array_index(self->entries, i);

		if (axis_secret_equal(hash, entry->hash) && found == NULL)
			found = entry;
	}
	if (found == NULL)
		match = AXIS_API_TOKEN_NONE;
	else if (found->revoked)
		match = AXIS_API_TOKEN_REVOKED;
	else if (found->expires_us != 0 && now_us >= found->expires_us)
		match = AXIS_API_TOKEN_EXPIRED;
	else
		match = AXIS_API_TOKEN_VALID;
	if (match == AXIS_API_TOKEN_VALID && info != NULL) {
		info->id = found->id;
		info->name = g_strdup(found->name);
		info->scope = found->scope;
		info->maker_id = found->maker_id;
		info->maker_name = g_strdup(found->maker_name);
	}
	g_mutex_unlock(&self->lock);

	return match;
}

gboolean
axis_api_tokens_note_use(
	AxisApiTokens *self,
	gint64         id,
	const gchar   *address,
	gint64         now_us
){
	gboolean write = FALSE;
	guint i;

	g_return_val_if_fail(self != NULL, FALSE);

	g_mutex_lock(&self->lock);
	for (i = 0; i < self->entries->len; i++) {
		Entry *entry = g_ptr_array_index(self->entries, i);

		if (entry->id != id)
			continue;
		if (entry->noted_us == 0 || now_us - entry->noted_us >= NOTE_EVERY_US) {
			entry->noted_us = now_us != 0 ? now_us : 1;
			g_free(entry->address);
			entry->address = g_strdup(address);
			write = TRUE;
		}
	}
	g_mutex_unlock(&self->lock);
	return write;
}

G_DEFINE_QUARK(axis-api-tokens-error-quark, axis_api_tokens_error)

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
){
	g_autoptr(AxisDbResult) result = NULL;
	g_autofree gchar *hash = NULL;
	g_autofree gchar *maker_text = g_strdup_printf("%" G_GINT64_FORMAT, maker_id);
	g_autofree gchar *days_text = g_strdup_printf("%u", days);
	g_autofree gchar *random = NULL;
	gchar *made;
	const gchar *params[6];
	gint64 expires_s = 0;
	gboolean taken = FALSE;
	AxisDbConn *conn;
	gboolean ok;

	g_return_val_if_fail(self != NULL && pool != NULL && maker_name != NULL && token != NULL && id != NULL, FALSE);

	*token = NULL;
	*id = 0;
	if (!axis_api_token_name_valid(name)) {
		g_set_error(error, AXIS_API_TOKENS_ERROR, AXIS_API_TOKENS_ERROR_NAME, "A token's name is 1 to %d characters "
			"of a-z, 0-9 and -, and starts with a letter.", AXIS_API_TOKEN_NAME_MAX);
		return FALSE;
	}
	random = axis_random_token();
	made = g_strconcat(AXIS_API_TOKEN_PREFIX, random, NULL);
	axis_secret_free(g_steal_pointer(&random));
	hash = axis_token_hash(made);
	params[0] = hash;
	params[1] = name;
	params[2] = scope == AXIS_API_SCOPE_ADD ? "{read,add}" : scope == AXIS_API_SCOPE_REPLACE ? "{read,act,replace}" :
		scope == AXIS_API_SCOPE_ACT ? "{read,act}" : "{read}";
	params[3] = maker_id > 0 ? maker_text : NULL;
	params[4] = maker_name;
	params[5] = days_text;
	conn = axis_db_pool_acquire(pool, error);
	if (conn == NULL) {
		axis_secret_free(made);
		return FALSE;
	}
	/* The count and the name are judged under the lock, with the insert:
	 * two at once cannot both take the last place, or one name. */
	ok = axis_db_conn_begin(conn, error) &&
	     axis_db_conn_exec(conn, "SELECT pg_advisory_xact_lock(hashtext('axis.api.token'), 0)", 0, NULL, NULL,
	                       error) &&
	     axis_db_conn_exec(conn, "SELECT (SELECT count(*) FROM api_token WHERE " ACTIVE ") < "
	                       G_STRINGIFY(AXIS_API_TOKENS_MAX_ACTIVE) ", EXISTS (SELECT 1 FROM api_token WHERE "
	                       "revoked_at IS NULL AND name = $1)", 1, &params[1], &result, error);
	if (ok) {
		gboolean room = FALSE;

		axis_db_result_get_boolean(result, 0, 0, &room);
		axis_db_result_get_boolean(result, 0, 1, &taken);
		if (!room) {
			g_set_error(error, AXIS_API_TOKENS_ERROR, AXIS_API_TOKENS_ERROR_FULL,
				"%d API tokens are active already; revoke one first.", AXIS_API_TOKENS_MAX_ACTIVE);
			ok = FALSE;
		} else if (taken) {
			g_set_error(error, AXIS_API_TOKENS_ERROR, AXIS_API_TOKENS_ERROR_NAME_TAKEN,
				"An active token is named %s already; choose another name.", name);
			ok = FALSE;
		}
	}
	g_clear_pointer(&result, axis_db_result_free);
	ok = ok && axis_db_conn_exec(conn, "INSERT INTO api_token (token_hash, name, scopes, made_by, made_by_name, "
	                       "expires_at) VALUES ($1, $2, $3::text[], $4::bigint, $5, CASE WHEN $6::int = 0 THEN NULL "
	                       "ELSE now() + make_interval(days => $6::int) END) RETURNING id, "
	                       "coalesce(extract(epoch FROM expires_at)::bigint, 0)", 6, params, &result, error);
	if (ok) {
		axis_db_result_get_int64(result, 0, 0, id);
		axis_db_result_get_int64(result, 0, 1, &expires_s);
	}
	ok = ok && axis_db_conn_commit(conn, error);
	if (!ok)
		axis_db_conn_rollback(conn, NULL);
	axis_db_pool_release(pool, conn);
	if (!ok) {
		axis_secret_free(made);
		*id = 0;
		return FALSE;
	}
	axis_api_tokens_put(self, *id, hash, name, scope, maker_id, maker_name, expires_s * G_USEC_PER_SEC, FALSE);
	*token = made;
	return TRUE;
}

gboolean
axis_api_tokens_revoke_stored(
	AxisApiTokens        *self,
	AxisDbPool           *pool,
	gint64                id,
	const gchar          *by,
	AxisApiRevokeReason   reason,
	gboolean             *changed,
	GError              **error
){
	g_autofree gchar *id_text = g_strdup_printf("%" G_GINT64_FORMAT, id);
	g_autoptr(AxisDbResult) result = NULL;
	g_autoptr(AxisDbResult) exists = NULL;
	const gchar *params[] = { id_text, by, axis_api_revoke_reason_to_string(reason) };

	g_return_val_if_fail(self != NULL && pool != NULL && by != NULL && changed != NULL, FALSE);

	*changed = FALSE;
	/* In memory first: refused from the very next request. */
	axis_api_tokens_revoke(self, id);
	if (!axis_db_pool_exec(pool, "UPDATE api_token SET revoked_at = now(), revoked_by = $2, revoked_reason = $3 "
	        "WHERE id = $1::bigint AND revoked_at IS NULL RETURNING id", 3, params, &result, error))
		return FALSE;
	if (axis_db_result_get_n_rows(result) > 0) {
		*changed = TRUE;
		return TRUE;
	}
	if (!axis_db_pool_exec(pool, "SELECT 1 FROM api_token WHERE id = $1::bigint", 1, params, &exists, error))
		return FALSE;
	if (axis_db_result_get_n_rows(exists) == 0) {
		g_set_error_literal(error, AXIS_API_TOKENS_ERROR, AXIS_API_TOKENS_ERROR_NOT_FOUND, "There is no such token.");
		return FALSE;
	}
	return TRUE;
}

gboolean
axis_api_tokens_revoke_all_of(
	AxisApiTokens  *self,
	AxisDbPool     *pool,
	gint64          maker_id,
	const gchar    *by,
	guint          *count,
	GError        **error
){
	g_autofree gchar *maker_text = g_strdup_printf("%" G_GINT64_FORMAT, maker_id);
	g_autoptr(AxisDbResult) result = NULL;
	g_autoptr(GArray) ids = NULL;
	const gchar *params[] = { maker_text, by };

	g_return_val_if_fail(self != NULL && pool != NULL && by != NULL, FALSE);

	if (count != NULL)
		*count = 0;
	ids = revoke_maker_in_memory(self, maker_id);
	if (!axis_db_pool_exec(pool, "UPDATE api_token SET revoked_at = now(), revoked_by = $2, revoked_reason = 'by-hand' "
	        "WHERE made_by = $1::bigint AND revoked_at IS NULL RETURNING id", 2, params, &result, error))
		return FALSE;
	if (count != NULL)
		*count = axis_db_result_get_n_rows(result);
	return TRUE;
}

gboolean
axis_api_tokens_revoke_maker(
	AxisApiTokens        *self,
	AxisDbConn           *conn,
	gint64                maker_id,
	const gchar          *by,
	AxisApiRevokeReason   reason,
	GError              **error
){
	g_autofree gchar *maker_text = g_strdup_printf("%" G_GINT64_FORMAT, maker_id);
	g_autoptr(GArray) ids = NULL;
	const gchar *params[] = { maker_text, by, axis_api_revoke_reason_to_string(reason) };

	g_return_val_if_fail(self != NULL && conn != NULL && by != NULL, FALSE);

	/* In memory first: whatever becomes of the transaction, the tokens of
	 * an account that is being disabled are refused from now on.  (If it
	 * rolls back, they stay refused until the daemon reloads them: the
	 * safer side.) */
	ids = revoke_maker_in_memory(self, maker_id);
	return axis_db_conn_exec(conn, "UPDATE api_token SET revoked_at = now(), revoked_by = $2, revoked_reason = $3 "
	        "WHERE made_by = $1::bigint AND revoked_at IS NULL", 3, params, NULL, error);
}

gboolean
axis_api_tokens_revoke_seen(
	AxisApiTokens  *self,
	AxisDbPool     *pool,
	const gchar    *token,
	gint64         *id,
	GError        **error
){
	g_autofree gchar *hash = NULL;
	gint64 found = 0;
	gboolean changed = FALSE;
	guint i;

	g_return_val_if_fail(self != NULL && pool != NULL, FALSE);

	if (id != NULL)
		*id = 0;
	if (!axis_api_token_is_wellformed(token))
		return TRUE;
	hash = axis_token_hash(token);
	g_mutex_lock(&self->lock);
	for (i = 0; i < self->entries->len; i++) {
		const Entry *entry = g_ptr_array_index(self->entries, i);

		if (axis_secret_equal(hash, entry->hash) && found == 0 && !entry->revoked)
			found = entry->id;
	}
	g_mutex_unlock(&self->lock);
	if (found == 0)
		return TRUE;
	if (id != NULL)
		*id = found;
	return axis_api_tokens_revoke_stored(self, pool, found, "axis", AXIS_API_REVOKED_SEEN_IN_ADDRESS, &changed, error);
}

gboolean
axis_api_tokens_write_use(
	AxisDbPool   *pool,
	gint64        id,
	const gchar  *address,
	GError      **error
){
	g_autofree gchar *id_text = g_strdup_printf("%" G_GINT64_FORMAT, id);
	g_autofree gchar *clean = NULL;
	const gchar *params[2];

	g_return_val_if_fail(pool != NULL, FALSE);

	/* An address is at most 64 characters with no control character, as
	 * the table requires; anything else is not written. */
	if (address != NULL && *address != '\0' && strlen(address) <= 64) {
		const gchar *p;

		clean = g_strdup(address);
		for (p = clean; *p != '\0'; p++) {
			if ((guchar)*p < 0x20 || *p == 0x7f) {
				g_clear_pointer(&clean, g_free);
				break;
			}
		}
	}
	params[0] = id_text;
	params[1] = clean;
	return axis_db_pool_exec(pool, "UPDATE api_token SET last_used_at = now(), last_address = $2 WHERE id = $1::bigint",
		2, params, NULL, error);
}

gboolean
axis_api_tokens_load(
	AxisApiTokens  *self,
	AxisDbConn     *conn,
	GError        **error
){
	g_autoptr(AxisDbResult) result = NULL;
	guint i;

	g_return_val_if_fail(self != NULL && conn != NULL, FALSE);

	if (!axis_db_conn_exec(conn, "SELECT id, token_hash, name, " SCOPE_OF("scopes") ", coalesce(made_by, 0), made_by_name, "
	        "coalesce(extract(epoch FROM expires_at)::bigint, 0), revoked_at IS NOT NULL FROM api_token ORDER BY id",
	        0, NULL, &result, error))
		return FALSE;
	for (i = 0; i < axis_db_result_get_n_rows(result); i++) {
		gint64 id = 0;
		gint64 maker = 0;
		gint64 expires = 0;
		gint64 scope = AXIS_API_SCOPE_READ;
		gboolean revoked = TRUE;

		if (!axis_db_result_get_int64(result, i, 0, &id) || !axis_db_result_get_int64(result, i, 3, &scope) ||
		    !axis_db_result_get_int64(result, i, 4, &maker) || !axis_db_result_get_int64(result, i, 6, &expires) ||
		    !axis_db_result_get_boolean(result, i, 7, &revoked))
			continue;
		axis_api_tokens_put(self, id, axis_db_result_get_text(result, i, 1), axis_db_result_get_text(result, i, 2), (AxisApiScope)scope,
			maker, axis_db_result_get_text(result, i, 5), expires * G_USEC_PER_SEC, revoked);
	}
	return TRUE;
}

void
axis_api_token_row_free(AxisApiTokenRow *row)
{
	if (row == NULL)
		return;
	g_free(row->name);
	g_free(row->maker_name);
	g_free(row->revoked_by);
	g_free(row->revoked_reason);
	g_free(row->last_address);
	g_free(row);
}

static gchar *
text_or_null(
	AxisDbResult *result,
	guint         row,
	guint         column
){
	return axis_db_result_is_null(result, row, column) ? NULL : g_strdup(axis_db_result_get_text(result, row, column));
}

GPtrArray *
axis_api_tokens_list(
	AxisDbPool  *pool,
	GError     **error
){
	g_autoptr(AxisDbResult) result = NULL;
	GPtrArray *rows;
	guint i;

	g_return_val_if_fail(pool != NULL, NULL);

	if (!axis_db_pool_exec(pool, "SELECT t.id, t.name, " SCOPE_OF("t.scopes") ", coalesce(t.made_by, 0), t.made_by_name, "
	        "extract(epoch FROM t.created_at)::bigint, coalesce(extract(epoch FROM t.expires_at)::bigint, 0), "
	        "coalesce(extract(epoch FROM t.revoked_at)::bigint, 0), t.revoked_by, t.revoked_reason, "
	        "coalesce(extract(epoch FROM t.last_used_at)::bigint, 0), t.last_address, "
	        "(SELECT count(*) FROM api_token_use u WHERE u.token_id = t.id AND u.started_at > now() - interval '24 hours') "
	        "FROM api_token t WHERE t.revoked_at IS NULL OR t.revoked_at > now() - interval '90 days' "
	        "ORDER BY t.revoked_at IS NOT NULL, t.created_at DESC, t.id DESC", 0, NULL, &result, error))
		return NULL;
	rows = g_ptr_array_new_with_free_func((GDestroyNotify)axis_api_token_row_free);
	for (i = 0; i < axis_db_result_get_n_rows(result); i++) {
		AxisApiTokenRow *row = g_new0(AxisApiTokenRow, 1);

		axis_db_result_get_int64(result, i, 0, &row->id);
		row->name = g_strdup(axis_db_result_get_text(result, i, 1));
		gint64 scope = AXIS_API_SCOPE_READ;

		axis_db_result_get_int64(result, i, 2, &scope);
		row->scope = (AxisApiScope)scope;
		axis_db_result_get_int64(result, i, 3, &row->maker_id);
		row->maker_name = g_strdup(axis_db_result_get_text(result, i, 4));
		axis_db_result_get_int64(result, i, 5, &row->created_s);
		axis_db_result_get_int64(result, i, 6, &row->expires_s);
		axis_db_result_get_int64(result, i, 7, &row->revoked_s);
		row->revoked_by = text_or_null(result, i, 8);
		row->revoked_reason = text_or_null(result, i, 9);
		axis_db_result_get_int64(result, i, 10, &row->last_used_s);
		row->last_address = text_or_null(result, i, 11);
		axis_db_result_get_int64(result, i, 12, &row->calls_today);
		g_ptr_array_add(rows, row);
	}
	return rows;
}

void
axis_api_token_use_free(AxisApiTokenUse *use)
{
	if (use == NULL)
		return;
	g_free(use->operation);
	g_free(use->target);
	g_free(use->outcome);
	g_free(use);
}

GPtrArray *
axis_api_tokens_uses(
	AxisDbPool  *pool,
	gint64       id,
	GError     **error
){
	g_autofree gchar *id_text = g_strdup_printf("%" G_GINT64_FORMAT, id);
	g_autoptr(AxisDbResult) result = NULL;
	const gchar *params[] = { id_text };
	GPtrArray *uses;
	guint i;

	g_return_val_if_fail(pool != NULL, NULL);

	if (!axis_db_pool_exec(pool, "SELECT operation, target, outcome, extract(epoch FROM started_at)::bigint "
	        "FROM api_token_use WHERE token_id = $1::bigint ORDER BY started_at DESC, id DESC LIMIT 50", 1, params,
	        &result, error))
		return NULL;
	uses = g_ptr_array_new_with_free_func((GDestroyNotify)axis_api_token_use_free);
	for (i = 0; i < axis_db_result_get_n_rows(result); i++) {
		AxisApiTokenUse *use = g_new0(AxisApiTokenUse, 1);

		use->operation = g_strdup(axis_db_result_get_text(result, i, 0));
		use->target = text_or_null(result, i, 1);
		use->outcome = text_or_null(result, i, 2);
		axis_db_result_get_int64(result, i, 3, &use->started_s);
		g_ptr_array_add(uses, use);
	}
	return uses;
}
