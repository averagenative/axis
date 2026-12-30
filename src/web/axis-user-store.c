/*
 * axis-user-store.c - accounts in the app_user table
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */

#include "web/axis-user-store.h"

#include <string.h>

G_DEFINE_QUARK(axis-user-error-quark, axis_user_error)

/* The columns every query returning accounts selects, in this order. */
#define USER_COLUMNS \
	"id, username, role, disabled, auth_epoch, " \
	"(extract(epoch FROM created_at) * 1000000)::bigint, theme, add_defaults::text, books_in_hand"

const gchar *
axis_user_role_to_string(AxisUserRole role)
{
	switch (role) {
	case AXIS_USER_ROLE_ADMIN:
		return "admin";
	case AXIS_USER_ROLE_REQUESTER:
		return "requester";
	case AXIS_USER_ROLE_USER:
	default:
		return "user";
	}
}

gboolean
axis_user_role_from_string(
	const gchar  *text,
	AxisUserRole *role
){
	if (g_strcmp0(text, "admin") == 0)
		*role = AXIS_USER_ROLE_ADMIN;
	else if (g_strcmp0(text, "user") == 0)
		*role = AXIS_USER_ROLE_USER;
	else if (g_strcmp0(text, "requester") == 0)
		*role = AXIS_USER_ROLE_REQUESTER;
	else
		return FALSE;
	return TRUE;
}

const gchar *
axis_user_check_requester_password(
	const gchar *username,
	const gchar *password
){
	static const gchar rule[] = "A requester's password needs at least 12 characters and must not contain the "
		"username.";
	g_autofree gchar *folded = NULL;

	if (password == NULL || !g_utf8_validate(password, -1, NULL) ||
	    g_utf8_strlen(password, -1) < AXIS_REQUESTER_PASSWORD_MIN_CHARS)
		return rule;
	/* Usernames are lower-case ASCII: the password is compared in that. */
	folded = g_ascii_strdown(password, -1);
	if (username != NULL && username[0] != '\0' && strstr(folded, username) != NULL)
		return rule;
	return NULL;
}

AxisUser *
axis_user_copy(const AxisUser *user)
{
	AxisUser *copy;

	g_return_val_if_fail(user != NULL, NULL);

	copy = g_new0(AxisUser, 1);
	*copy = *user;
	copy->username = g_strdup(user->username);
	copy->theme = g_strdup(user->theme);
	copy->add_defaults = g_strdup(user->add_defaults);

	return copy;
}

void
axis_user_free(AxisUser *user)
{
	if (user == NULL)
		return;

	g_free(user->username);
	g_free(user->theme);
	g_free(user->add_defaults);
	g_free(user);
}

/* The account in @row of @result (USER_COLUMNS first). */
static AxisUser *
user_from_row(
	AxisDbResult *result,
	guint         row
){
	AxisUser *user = g_new0(AxisUser, 1);
	gint64 epoch = 0;

	axis_db_result_get_int64(result, row, 0, &user->id);
	user->username = g_strdup(axis_db_result_get_text(result, row, 1));
	/* A role this build does not know is the weakest one, never a stronger. */
	if (!axis_user_role_from_string(axis_db_result_get_text(result, row, 2), &user->role))
		user->role = AXIS_USER_ROLE_REQUESTER;
	axis_db_result_get_boolean(result, row, 3, &user->disabled);
	axis_db_result_get_int64(result, row, 4, &epoch);
	user->epoch = (gint)epoch;
	axis_db_result_get_int64(result, row, 5, &user->created_us);
	if (!axis_db_result_is_null(result, row, 6))
		user->theme = g_strdup(axis_db_result_get_text(result, row, 6));
	if (!axis_db_result_is_null(result, row, 7))
		user->add_defaults = g_strdup(axis_db_result_get_text(result, row, 7));
	axis_db_result_get_boolean(result, row, 8, &user->books_in_hand);

	return user;
}

GPtrArray *
axis_user_store_list(
	AxisDbPool  *pool,
	GError     **error
){
	g_autoptr(AxisDbResult) result = NULL;
	GPtrArray *users;
	guint i;

	if (!axis_db_pool_exec(pool,
	                       "SELECT " USER_COLUMNS " FROM app_user ORDER BY username",
	                       0, NULL, &result, error))
		return NULL;

	users = g_ptr_array_new_with_free_func((GDestroyNotify)axis_user_free);
	for (i = 0; i < axis_db_result_get_n_rows(result); i++)
		g_ptr_array_add(users, user_from_row(result, i));

	return users;
}

static gboolean
find_by(
	AxisDbPool   *pool,
	const gchar  *sql,
	const gchar  *value,
	AxisUser    **user,
	gchar       **password_hash,
	GError      **error
){
	g_autoptr(AxisDbResult) result = NULL;
	const gchar *params[1];

	*user = NULL;
	if (password_hash != NULL)
		*password_hash = NULL;

	params[0] = value;
	if (!axis_db_pool_exec(pool, sql, 1, params, &result, error))
		return FALSE;

	if (axis_db_result_get_n_rows(result) == 0)
		return TRUE;

	*user = user_from_row(result, 0);
	if (password_hash != NULL)
		*password_hash = g_strdup(axis_db_result_get_text(result, 0, 9));

	return TRUE;
}

gboolean
axis_user_store_find(
	AxisDbPool   *pool,
	const gchar  *username,
	AxisUser    **user,
	gchar       **password_hash,
	GError      **error
){
	g_return_val_if_fail(username != NULL, FALSE);
	g_return_val_if_fail(user != NULL, FALSE);

	return find_by(pool,
		"SELECT " USER_COLUMNS ", password_hash FROM app_user WHERE username = $1",
		username, user, password_hash, error);
}

gboolean
axis_user_store_get(
	AxisDbPool   *pool,
	gint64        id,
	AxisUser    **user,
	gchar       **password_hash,
	GError      **error
){
	gchar id_text[32];

	g_return_val_if_fail(user != NULL, FALSE);

	g_snprintf(id_text, sizeof(id_text), "%" G_GINT64_FORMAT, id);
	return find_by(pool,
		"SELECT " USER_COLUMNS ", password_hash FROM app_user WHERE id = $1",
		id_text, user, password_hash, error);
}

AxisUser *
axis_user_store_create_first_admin(
	AxisDbPool   *pool,
	const gchar  *username,
	const gchar  *password_hash,
	GError      **error
){
	g_autoptr(AxisDbResult) result = NULL;
	g_autoptr(GError) local = NULL;
	const gchar *params[2];

	g_return_val_if_fail(username != NULL, NULL);
	g_return_val_if_fail(password_hash != NULL, NULL);

	params[0] = username;
	params[1] = password_hash;
	if (!axis_db_pool_exec(pool,
	                       "INSERT INTO app_user (username, password_hash, role, setup_admin) "
	                       "SELECT $1, $2, 'admin', true "
	                       "WHERE NOT EXISTS (SELECT 1 FROM app_user) "
	                       "RETURNING " USER_COLUMNS,
	                       2, params, &result, &local)) {
		if (g_error_matches(local, AXIS_DB_ERROR, AXIS_DB_ERROR_UNIQUE_VIOLATION)) {
			g_set_error_literal(error, AXIS_USER_ERROR, AXIS_USER_ERROR_SETUP_CLOSED,
				"an account already exists");
			return NULL;
		}
		g_propagate_error(error, g_steal_pointer(&local));
		return NULL;
	}

	if (axis_db_result_get_n_rows(result) == 0) {
		g_set_error_literal(error, AXIS_USER_ERROR, AXIS_USER_ERROR_SETUP_CLOSED,
			"an account already exists");
		return NULL;
	}

	return user_from_row(result, 0);
}

AxisUser *
axis_user_store_create(
	AxisDbPool   *pool,
	const gchar  *username,
	const gchar  *password_hash,
	AxisUserRole  role,
	GError      **error
){
	g_autoptr(AxisDbResult) result = NULL;
	g_autoptr(GError) local = NULL;
	const gchar *params[3];

	g_return_val_if_fail(username != NULL, NULL);
	g_return_val_if_fail(password_hash != NULL, NULL);

	params[0] = username;
	params[1] = password_hash;
	params[2] = axis_user_role_to_string(role);
	if (!axis_db_pool_exec(pool,
	                       "INSERT INTO app_user (username, password_hash, role,"
	                       " request_auto_movies, request_auto_series, request_auto_books) "
	                       "VALUES ($1, $2, $3,"
	                       " COALESCE((SELECT value = 'true'::jsonb FROM setting"
	                       "  WHERE key = 'requests.new_auto_movies'), false),"
	                       " COALESCE((SELECT value = 'true'::jsonb FROM setting"
	                       "  WHERE key = 'requests.new_auto_series'), false),"
	                       " COALESCE((SELECT value = 'true'::jsonb FROM setting"
	                       "  WHERE key = 'requests.new_auto_books'), false)) "
	                       "RETURNING " USER_COLUMNS,
	                       3, params, &result, &local)) {
		if (g_error_matches(local, AXIS_DB_ERROR, AXIS_DB_ERROR_UNIQUE_VIOLATION)) {
			g_set_error_literal(error, AXIS_USER_ERROR, AXIS_USER_ERROR_EXISTS,
				"an account with that name exists");
			return NULL;
		}
		g_propagate_error(error, g_steal_pointer(&local));
		return NULL;
	}

	return user_from_row(result, 0);
}

/*
 * Runs @body in a transaction on one connection, committing if it
 * succeeds and rolling back otherwise.
 */
typedef gboolean (*TxnBody)(AxisDbConn *conn, gpointer data, GError **error);

static gboolean
in_transaction(
	AxisDbPool  *pool,
	TxnBody      body,
	gpointer     data,
	GError     **error
){
	AxisDbConn *conn;
	gboolean ok;

	conn = axis_db_pool_acquire(pool, error);
	if (conn == NULL)
		return FALSE;

	ok = axis_db_conn_begin(conn, error) &&
	     body(conn, data, error) &&
	     axis_db_conn_commit(conn, error);
	if (!ok)
		axis_db_conn_rollback(conn, NULL);

	axis_db_pool_release(pool, conn);
	return ok;
}

typedef struct
{
	const gchar *id;
	const gchar *hash;
	const gchar *keep;
	gint         epoch;
} SetPassword;

static gboolean
set_password_body(
	AxisDbConn  *conn,
	gpointer     data,
	GError     **error
){
	SetPassword *op = data;
	g_autoptr(AxisDbResult) result = NULL;
	const gchar *params[3];
	gint64 epoch = 0;
	gchar epoch_text[32];

	params[0] = op->id;
	params[1] = op->hash;
	if (!axis_db_conn_exec(conn,
	                       "UPDATE app_user SET password_hash = $2, auth_epoch = auth_epoch + 1, "
	                       "updated_at = now() WHERE id = $1 RETURNING auth_epoch",
	                       2, params, &result, error))
		return FALSE;
	if (axis_db_result_get_n_rows(result) == 0) {
		g_set_error_literal(error, AXIS_USER_ERROR, AXIS_USER_ERROR_NOT_FOUND,
			"the account no longer exists");
		return FALSE;
	}
	axis_db_result_get_int64(result, 0, 0, &epoch);
	op->epoch = (gint)epoch;

	params[1] = op->keep;
	if (!axis_db_conn_exec(conn,
	                       "DELETE FROM web_session WHERE user_id = $1 "
	                       "AND token_hash IS DISTINCT FROM $2",
	                       2, params, NULL, error))
		return FALSE;

	if (op->keep != NULL) {
		g_snprintf(epoch_text, sizeof(epoch_text), "%d", op->epoch);
		params[1] = op->keep;
		params[2] = epoch_text;
		if (!axis_db_conn_exec(conn,
		                       "UPDATE web_session SET user_epoch = $3 "
		                       "WHERE user_id = $1 AND token_hash = $2",
		                       3, params, NULL, error))
			return FALSE;
	}

	return TRUE;
}

gboolean
axis_user_store_set_password(
	AxisDbPool   *pool,
	gint64        id,
	const gchar  *password_hash,
	const gchar  *keep_token_hash,
	gint         *epoch,
	GError      **error
){
	gchar id_text[32];
	SetPassword op;

	g_return_val_if_fail(password_hash != NULL, FALSE);

	g_snprintf(id_text, sizeof(id_text), "%" G_GINT64_FORMAT, id);
	memset(&op, 0, sizeof(op));
	op.id = id_text;
	op.hash = password_hash;
	op.keep = keep_token_hash;

	if (!in_transaction(pool, set_password_body, &op, error))
		return FALSE;

	if (epoch != NULL)
		*epoch = op.epoch;
	return TRUE;
}

typedef struct
{
	const gchar *id;
	gint         epoch;
} EndPortalSessions;

static gboolean
end_portal_sessions_body(
	AxisDbConn  *conn,
	gpointer     data,
	GError     **error
){
	EndPortalSessions *op = data;
	g_autoptr(AxisDbResult) result = NULL;
	const gchar *params[1];
	gint64 epoch = 0;

	params[0] = op->id;
	if (!axis_db_conn_exec(conn,
	                       "UPDATE app_user SET auth_epoch = auth_epoch + CASE WHEN role = 'requester' THEN 1 ELSE 0 END, "
	                       "updated_at = now() WHERE id = $1 RETURNING auth_epoch",
	                       1, params, &result, error))
		return FALSE;
	if (axis_db_result_get_n_rows(result) == 0) {
		g_set_error_literal(error, AXIS_USER_ERROR, AXIS_USER_ERROR_NOT_FOUND,
			"the account no longer exists");
		return FALSE;
	}
	axis_db_result_get_int64(result, 0, 0, &epoch);
	op->epoch = (gint)epoch;

	return axis_db_conn_exec(conn, "DELETE FROM web_session WHERE user_id = $1 AND kind = 'portal'", 1, params, NULL,
		error);
}

gboolean
axis_user_store_end_portal_sessions(
	AxisDbPool  *pool,
	gint64       id,
	gint        *epoch,
	GError     **error
){
	gchar id_text[32];
	EndPortalSessions op;

	g_return_val_if_fail(epoch != NULL, FALSE);

	g_snprintf(id_text, sizeof(id_text), "%" G_GINT64_FORMAT, id);
	memset(&op, 0, sizeof(op));
	op.id = id_text;
	if (!in_transaction(pool, end_portal_sessions_body, &op, error))
		return FALSE;

	*epoch = op.epoch;
	return TRUE;
}

gboolean
axis_user_store_replace_hash(
	AxisDbPool   *pool,
	gint64        id,
	const gchar  *old_hash,
	const gchar  *new_hash,
	GError      **error
){
	gchar id_text[32];
	const gchar *params[3];

	g_return_val_if_fail(old_hash != NULL, FALSE);
	g_return_val_if_fail(new_hash != NULL, FALSE);

	g_snprintf(id_text, sizeof(id_text), "%" G_GINT64_FORMAT, id);
	params[0] = id_text;
	params[1] = old_hash;
	params[2] = new_hash;

	return axis_db_pool_exec(pool,
		"UPDATE app_user SET password_hash = $3, updated_at = now() "
		"WHERE id = $1 AND password_hash = $2",
		3, params, NULL, error);
}

typedef enum
{
	CHANGE_DISABLE,
	CHANGE_ENABLE,
	CHANGE_MAKE_ADMIN,
	CHANGE_MAKE_USER,
	CHANGE_MAKE_REQUESTER,
	CHANGE_DELETE
} Change;

/* The role a change gives, or %NULL when it is not a change of the role. */
static const gchar *
change_role(Change change)
{
	switch (change) {
	case CHANGE_MAKE_ADMIN:
		return "admin";
	case CHANGE_MAKE_USER:
		return "user";
	case CHANGE_MAKE_REQUESTER:
		return "requester";
	default:
		return NULL;
	}
}

typedef struct
{
	const gchar *id;
	Change       change;
	const gchar *hash;	/* a role change: the new password's, or NULL */
	AxisUser    *result;	/* out */
} UserChange;

/*
 * Whether the change takes away an enabled administrator: then another
 * one must remain.  Called with the advisory lock held, so no other such
 * change can run between this check and the update.
 */
static gboolean
check_not_last_admin(
	AxisDbConn  *conn,
	UserChange  *op,
	GError     **error
){
	g_autoptr(AxisDbResult) target = NULL;
	g_autoptr(AxisDbResult) others = NULL;
	const gchar *params[1];
	gboolean disabled = FALSE;
	gint64 count = 0;

	params[0] = op->id;
	if (!axis_db_conn_exec(conn, "SELECT role, disabled FROM app_user WHERE id = $1",
	                       1, params, &target, error))
		return FALSE;
	if (axis_db_result_get_n_rows(target) == 0) {
		g_set_error_literal(error, AXIS_USER_ERROR, AXIS_USER_ERROR_NOT_FOUND,
			"the account no longer exists");
		return FALSE;
	}

	axis_db_result_get_boolean(target, 0, 1, &disabled);
	if (g_strcmp0(axis_db_result_get_text(target, 0, 0), "admin") != 0 || disabled)
		return TRUE;	/* not an enabled administrator: nothing is lost */
	if (op->change == CHANGE_ENABLE || op->change == CHANGE_MAKE_ADMIN)
		return TRUE;

	if (!axis_db_conn_exec(conn,
	                       "SELECT count(*) FROM app_user "
	                       "WHERE role = 'admin' AND NOT disabled AND id <> $1",
	                       1, params, &others, error))
		return FALSE;
	axis_db_result_get_int64(others, 0, 0, &count);
	if (count == 0) {
		g_set_error_literal(error, AXIS_USER_ERROR, AXIS_USER_ERROR_LAST_ADMIN,
			"it is the only enabled administrator");
		return FALSE;
	}

	return TRUE;
}

/* What revokes an account's API tokens (axis_user_store_set_revoke_func()). */
static GMutex             revoke_lock;
static AxisUserRevokeFunc revoke_func;
static gpointer           revoke_data;

void
axis_user_store_set_revoke_func(
	AxisUserRevokeFunc func,
	gpointer           user_data
){
	g_mutex_lock(&revoke_lock);
	revoke_func = func;
	revoke_data = user_data;
	g_mutex_unlock(&revoke_lock);
}

/* An account that is disabled, stops being an administrator, or is deleted
 * loses its API tokens in the same transaction (add-automation-api). */
static gboolean
revoke_tokens(
	AxisDbConn      *conn,
	gint64           id,
	AxisUserRevoke   why,
	GError         **error
){
	AxisUserRevokeFunc func;
	gpointer data;

	g_mutex_lock(&revoke_lock);
	func = revoke_func;
	data = revoke_data;
	g_mutex_unlock(&revoke_lock);
	return func == NULL || func(conn, id, why, data, error);
}

static gboolean
user_change_body(
	AxisDbConn  *conn,
	gpointer     data,
	GError     **error
){
	UserChange *op = data;
	g_autoptr(AxisDbResult) result = NULL;
	const gchar *params[3];
	const gchar *sql = NULL;
	const gchar *role = change_role(op->change);
	gboolean ends_sessions = op->change == CHANGE_DISABLE;
	gboolean demoted = FALSE;
	guint n_params = 1;

	if (!axis_db_conn_exec(conn, "SELECT pg_advisory_xact_lock(" AXIS_USER_LOCK_KEY ")",
	                       0, NULL, NULL, error))
		return FALSE;
	if (!check_not_last_admin(conn, op, error))
		return FALSE;

	params[0] = op->id;
	params[1] = role;
	params[2] = NULL;
	/* A change of the role: the row is locked, and only a role that differs
	 * moves the account to a new epoch and ends its sessions.  A requester's
	 * password went through the request portal: leaving the role, the
	 * account takes a new one, or does not leave it. */
	if (role != NULL) {
		g_autoptr(AxisDbResult) current = NULL;
		const gchar *was;

		if (!axis_db_conn_exec(conn, "SELECT role FROM app_user WHERE id = $1 FOR UPDATE", 1, params, &current, error))
			return FALSE;
		if (axis_db_result_get_n_rows(current) == 0) {
			g_set_error_literal(error, AXIS_USER_ERROR, AXIS_USER_ERROR_NOT_FOUND,
				"the account no longer exists");
			return FALSE;
		}
		was = axis_db_result_get_text(current, 0, 0);
		ends_sessions = g_strcmp0(was, role) != 0;
		demoted = g_strcmp0(was, "admin") == 0 && g_strcmp0(role, "admin") != 0;
		/* (A role this build does not know reads as a requester's.) */
		if (ends_sessions && g_strcmp0(was, "admin") != 0 && g_strcmp0(was, "user") != 0) {
			if (op->hash == NULL) {
				g_set_error_literal(error, AXIS_USER_ERROR, AXIS_USER_ERROR_NEEDS_PASSWORD,
					"a requester given another role needs a new password");
				return FALSE;
			}
			params[2] = op->hash;
		}
		n_params = 3;
	}

	/* Its API tokens go with what made them usable, in this transaction. */
	{
		gint64 id = g_ascii_strtoll(op->id, NULL, 10);
		gboolean ok = TRUE;

		if (op->change == CHANGE_DISABLE)
			ok = revoke_tokens(conn, id, AXIS_USER_REVOKE_DISABLED, error);
		else if (op->change == CHANGE_DELETE)
			ok = revoke_tokens(conn, id, AXIS_USER_REVOKE_DELETED, error);
		else if ((op->change == CHANGE_MAKE_USER || op->change == CHANGE_MAKE_REQUESTER) && ends_sessions)
			ok = revoke_tokens(conn, id, AXIS_USER_REVOKE_DEMOTED, error);
		if (!ok)
			return FALSE;
	}

	/* The device addresses that an administrator approved for themselves wait
	 * again once they are not one (Send to Kindle, add-books-module section
	 * 6c, "An administrator made a user"), in this transaction. */
	if (demoted &&
	    !axis_db_conn_exec(conn, "UPDATE book_device SET state = 'waiting', decided_by = NULL, decided_by_name = NULL,"
	        " decided_at = NULL WHERE user_id = $1 AND decided_by = $1 AND state = 'approved'", 1, params, NULL, error))
		return FALSE;

	switch (op->change) {
	case CHANGE_DISABLE:
		sql = "UPDATE app_user SET disabled = true, auth_epoch = auth_epoch + 1, "
		      "updated_at = now() WHERE id = $1 RETURNING " USER_COLUMNS;
		break;
	case CHANGE_ENABLE:
		sql = "UPDATE app_user SET disabled = false, updated_at = now() "
		      "WHERE id = $1 RETURNING " USER_COLUMNS;
		break;
	case CHANGE_MAKE_ADMIN:
	case CHANGE_MAKE_USER:
	case CHANGE_MAKE_REQUESTER:
		sql = "UPDATE app_user SET auth_epoch = auth_epoch + CASE WHEN role <> $2 THEN 1 ELSE 0 END, role = $2, "
		      "password_hash = coalesce($3, password_hash), updated_at = now() WHERE id = $1 RETURNING " USER_COLUMNS;
		break;
	case CHANGE_DELETE:
		sql = "DELETE FROM app_user WHERE id = $1 RETURNING " USER_COLUMNS;
		break;
	}

	if (!axis_db_conn_exec(conn, sql, n_params, params, &result, error))
		return FALSE;
	if (axis_db_result_get_n_rows(result) == 0) {
		g_set_error_literal(error, AXIS_USER_ERROR, AXIS_USER_ERROR_NOT_FOUND,
			"the account no longer exists");
		return FALSE;
	}
	op->result = user_from_row(result, 0);

	/* Of every kind: the engine's sessions and the portal's proofs alike. */
	if (ends_sessions &&
	    !axis_db_conn_exec(conn, "DELETE FROM web_session WHERE user_id = $1",
	                       1, params, NULL, error))
		return FALSE;

	return TRUE;
}

static AxisUser *
user_change(
	AxisDbPool   *pool,
	gint64        id,
	Change        change,
	const gchar  *hash,
	GError      **error
){
	gchar id_text[32];
	UserChange op;

	g_snprintf(id_text, sizeof(id_text), "%" G_GINT64_FORMAT, id);
	memset(&op, 0, sizeof(op));
	op.id = id_text;
	op.change = change;
	op.hash = hash;

	if (!in_transaction(pool, user_change_body, &op, error)) {
		axis_user_free(op.result);
		return NULL;
	}

	return op.result;
}

AxisUser *
axis_user_store_set_disabled(
	AxisDbPool   *pool,
	gint64        id,
	gboolean      disabled,
	GError      **error
){
	return user_change(pool, id, disabled ? CHANGE_DISABLE : CHANGE_ENABLE, NULL, error);
}

AxisUser *
axis_user_store_set_role(
	AxisDbPool   *pool,
	gint64        id,
	AxisUserRole  role,
	const gchar  *password_hash,
	GError      **error
){
	return user_change(pool, id, role == AXIS_USER_ROLE_ADMIN ? CHANGE_MAKE_ADMIN :
		role == AXIS_USER_ROLE_REQUESTER ? CHANGE_MAKE_REQUESTER : CHANGE_MAKE_USER, password_hash, error);
}

AxisUser *
axis_user_store_set_books_in_hand(
	AxisDbPool   *pool,
	gint64        id,
	gboolean      on,
	GError      **error
){
	g_autoptr(AxisDbResult) result = NULL;
	gchar id_text[32];
	const gchar *params[2];

	g_snprintf(id_text, sizeof(id_text), "%" G_GINT64_FORMAT, id);
	params[0] = id_text;
	params[1] = on ? "true" : "false";
	/* Only a user's: an administrator may always, a requester never. */
	if (!axis_db_pool_exec(pool,
	                       "UPDATE app_user SET books_in_hand = $2::boolean, updated_at = now() "
	                       "WHERE id = $1 AND role = 'user' RETURNING " USER_COLUMNS,
	                       2, params, &result, error))
		return NULL;
	if (axis_db_result_get_n_rows(result) == 0) {
		g_set_error_literal(error, AXIS_USER_ERROR, AXIS_USER_ERROR_NOT_FOUND,
			"the account no longer exists, or is not a user's");
		return NULL;
	}
	return user_from_row(result, 0);
}

gboolean
axis_user_store_set_theme(
	AxisDbPool   *pool,
	gint64        id,
	const gchar  *theme,
	GError      **error
){
	g_autoptr(AxisDbResult) result = NULL;
	gchar id_text[32];
	const gchar *params[2];

	g_snprintf(id_text, sizeof(id_text), "%" G_GINT64_FORMAT, id);
	params[0] = id_text;
	params[1] = theme;
	if (!axis_db_pool_exec(pool,
	                       "UPDATE app_user SET theme = $2, updated_at = now() "
	                       "WHERE id = $1 RETURNING id",
	                       2, params, &result, error))
		return FALSE;

	if (axis_db_result_get_n_rows(result) == 0) {
		g_set_error_literal(error, AXIS_USER_ERROR, AXIS_USER_ERROR_NOT_FOUND,
			"the account no longer exists");
		return FALSE;
	}

	return TRUE;
}

gboolean
axis_user_store_set_add_defaults(
	AxisDbPool   *pool,
	gint64        id,
	const gchar  *kind,
	const gchar  *values,
	gchar       **all,
	GError      **error
){
	g_autoptr(AxisDbResult) result = NULL;
	gchar id_text[32];
	const gchar *params[3];

	g_return_val_if_fail(kind != NULL && values != NULL, FALSE);

	*all = NULL;
	g_snprintf(id_text, sizeof(id_text), "%" G_GINT64_FORMAT, id);
	params[0] = id_text;
	params[1] = kind;
	params[2] = values;
	if (!axis_db_pool_exec(pool,
	                       "UPDATE app_user SET add_defaults = jsonb_set(add_defaults, ARRAY[$2], $3::jsonb), "
	                       "updated_at = now() WHERE id = $1 RETURNING add_defaults::text",
	                       3, params, &result, error))
		return FALSE;

	if (axis_db_result_get_n_rows(result) == 0) {
		g_set_error_literal(error, AXIS_USER_ERROR, AXIS_USER_ERROR_NOT_FOUND,
			"the account no longer exists");
		return FALSE;
	}
	*all = g_strdup(axis_db_result_get_text(result, 0, 0));

	return TRUE;
}

gboolean
axis_user_store_delete(
	AxisDbPool   *pool,
	gint64        id,
	GError      **error
){
	AxisUser *deleted = user_change(pool, id, CHANGE_DELETE, NULL, error);

	if (deleted == NULL)
		return FALSE;

	axis_user_free(deleted);
	return TRUE;
}
