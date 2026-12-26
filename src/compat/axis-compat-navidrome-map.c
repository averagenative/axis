/*
 * axis-compat-navidrome-map.c - which Navidrome library holds each Music
 * folder, and where Navidrome sees it
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */

#include "compat/axis-compat-navidrome-map.h"

#include <string.h>

#include "compat/axis-compat-notify.h"
#include "compat/axis-compat-private.h"
#include "compat/axis-compat-report.h"

static void
root_free(AxisCompatNavidromeRoot *root)
{
	g_free(root->name);
	g_free(root->path);
	g_free(root->library_id);
	g_free(root->server_path);
	g_free(root);
}

void
axis_compat_navidrome_form_clear(AxisCompatNavidromeForm *form)
{
	if (form == NULL)
		return;
	g_clear_pointer(&form->roots, g_ptr_array_unref);
	g_clear_pointer(&form->libraries, g_ptr_array_unref);
}

gboolean
axis_compat_navidrome_load_form(
	AxisCompat               *self,
	AxisCompatNavidromeForm  *form,
	GError                  **error
){
	g_autoptr(AxisDbResult) roots = NULL;
	g_autoptr(AxisDbResult) libraries = NULL;
	g_autoptr(GPtrArray) map = NULL;
	AxisDbConn *conn;
	gboolean ok;
	guint i;

	memset(form, 0, sizeof(*form));
	conn = axis_db_pool_acquire(self->pool, error);
	if (conn == NULL)
		return FALSE;
	ok = axis_compat_load_path_map(conn, AXIS_COMPAT_KIND_NAVIDROME, &map, error) &&
	     axis_db_conn_exec(conn,
	        "SELECT r.id, r.name, CASE WHEN r.rel_path = '' THEN v.path ELSE v.path || '/' || r.rel_path END,"
	        " n.library_id FROM library_root r JOIN volume v ON v.id = r.volume_id"
	        " LEFT JOIN navidrome_root n ON n.root_id = r.id WHERE r.media_type = 'music' ORDER BY r.id",
	        0, NULL, &roots, error) &&
	     axis_db_conn_exec(conn, "SELECT library_id, name FROM navidrome_library ORDER BY name, library_id", 0, NULL,
	        &libraries, error);
	axis_db_pool_release(self->pool, conn);
	if (!ok)
		return FALSE;
	form->roots = g_ptr_array_new_with_free_func((GDestroyNotify)root_free);
	form->libraries = g_ptr_array_new_with_free_func((GDestroyNotify)axis_compat_navidrome_folder_free);
	for (i = 0; i < axis_db_result_get_n_rows(roots); i++) {
		AxisCompatNavidromeRoot *root = g_new0(AxisCompatNavidromeRoot, 1);

		axis_db_result_get_int64(roots, i, 0, &root->root_id);
		root->name = g_strdup(axis_db_result_get_text(roots, i, 1));
		root->path = g_strdup(axis_db_result_get_text(roots, i, 2));
		root->library_id = g_strdup(axis_db_result_get_text(roots, i, 3));
		root->server_path = axis_compat_path_map_reverse(map, root->path);
		g_ptr_array_add(form->roots, root);
	}
	for (i = 0; i < axis_db_result_get_n_rows(libraries); i++) {
		AxisCompatNavidromeFolder *library = g_new0(AxisCompatNavidromeFolder, 1);

		library->id = g_strdup(axis_db_result_get_text(libraries, i, 0));
		library->name = g_strdup(axis_db_result_get_text(libraries, i, 1));
		g_ptr_array_add(form->libraries, library);
	}
	return TRUE;
}

static gboolean
invalid(
	gchar      **problem,
	GError     **error,
	const gchar *text
){
	if (problem != NULL)
		*problem = g_strdup(text);
	g_set_error_literal(error, AXIS_COMPAT_ERROR, AXIS_COMPAT_ERROR_INVALID, "invalid choice");
	return FALSE;
}

/* The choice, written in one transaction once everything is checked: the
 * folder's earlier path for Navidrome goes, and (unless @library_id is
 * %NULL, for none) its new path and library come.  A path that another
 * folder has already is a problem, and nothing is changed. */
static gboolean
write_choice(
	AxisCompat   *self,
	const gchar  *root_id,
	const gchar  *axis_path,
	const gchar  *library_id,
	const gchar  *server_path,
	gchar       **problem,
	GError      **error
){
	g_autoptr(GError) local = NULL;
	const gchar *params[3];
	AxisDbConn *conn;
	gboolean ok;

	conn = axis_db_pool_acquire(self->pool, error);
	if (conn == NULL)
		return FALSE;
	ok = axis_db_conn_begin(conn, &local);
	params[0] = axis_path;
	ok = ok && axis_db_conn_exec(conn,
		"DELETE FROM compat_path_map WHERE server_kind = 'navidrome' AND axis_path = $1::text", 1, params, NULL, &local);
	params[0] = root_id;
	if (ok && library_id == NULL)
		ok = axis_db_conn_exec(conn, "DELETE FROM navidrome_root WHERE root_id = $1::bigint", 1, params, NULL, &local);
	if (ok && library_id != NULL) {
		params[0] = server_path;
		params[1] = axis_path;
		ok = axis_db_conn_exec(conn,
			"INSERT INTO compat_path_map (server_path, axis_path, server_kind) VALUES ($1::text, $2::text, 'navidrome')",
			2, params, NULL, &local);
		params[0] = root_id;
		params[1] = library_id;
		ok = ok && axis_db_conn_exec(conn,
			"INSERT INTO navidrome_root (root_id, library_id) VALUES ($1::bigint, $2::text)"
			" ON CONFLICT (root_id) DO UPDATE SET library_id = EXCLUDED.library_id", 2, params, NULL, &local);
	}
	ok = ok && axis_db_conn_commit(conn, &local);
	if (!ok)
		axis_db_conn_rollback(conn, NULL);
	axis_db_pool_release(self->pool, conn);
	if (ok)
		return TRUE;
	if (g_error_matches(local, AXIS_DB_ERROR, AXIS_DB_ERROR_UNIQUE_VIOLATION))
		return invalid(problem, error, "Another folder is mapped to that path already. Give each Music folder the "
			"path where Navidrome sees it.");
	g_propagate_error(error, g_steal_pointer(&local));
	return FALSE;
}

gboolean
axis_compat_navidrome_choose(
	AxisCompat   *self,
	gint64        root_id,
	const gchar  *library_id,
	const gchar  *server_path,
	gchar       **problem,
	GError      **error
){
	g_autoptr(AxisDbResult) root = NULL;
	g_autoptr(AxisDbResult) listed = NULL;
	g_autoptr(GError) local = NULL;
	g_autofree gchar *id = g_strdup_printf("%" G_GINT64_FORMAT, root_id);
	g_autofree gchar *axis_path = NULL;
	g_autofree gchar *clean = NULL;
	g_autofree gchar *why = NULL;
	const gchar *params[1];
	gboolean none = library_id == NULL || library_id[0] == '\0';
	guint count = 0;

	if (problem != NULL)
		*problem = NULL;
	/* Everything is checked first: a refused choice changes nothing. */
	params[0] = id;
	if (!axis_db_pool_exec(self->pool,
	        "SELECT CASE WHEN r.rel_path = '' THEN v.path ELSE v.path || '/' || r.rel_path END"
	        " FROM library_root r JOIN volume v ON v.id = r.volume_id WHERE r.id = $1::bigint AND r.media_type = 'music'",
	        1, params, &root, error))
		return FALSE;
	if (axis_db_result_get_n_rows(root) == 0)
		return invalid(problem, error, "That is not a library folder of Music.");
	axis_path = axis_compat_path_normalize(axis_db_result_get_text(root, 0, 0), NULL);
	if (axis_path == NULL)
		return invalid(problem, error, "Axis cannot name that folder.");
	if (none)
		return write_choice(self, id, axis_path, NULL, NULL, problem, error);
	if (!axis_compat_navidrome_id_valid(library_id))
		return invalid(problem, error, "That is not a Navidrome library.");
	params[0] = library_id;
	if (!axis_db_pool_exec(self->pool, "SELECT 1 FROM navidrome_library WHERE library_id = $1::text", 1, params,
	        &listed, error))
		return FALSE;
	if (axis_db_result_get_n_rows(listed) == 0)
		return invalid(problem, error, "Navidrome did not list that library at the last test of the connection. "
			"Test the connection, then choose again.");
	clean = axis_compat_path_normalize(server_path, &why);
	if (clean == NULL) {
		if (problem != NULL)
			*problem = g_strdup_printf("Where Navidrome sees the folder %s.", why != NULL ? why : "is not a path");
		g_set_error_literal(error, AXIS_COMPAT_ERROR, AXIS_COMPAT_ERROR_INVALID, "invalid path");
		return FALSE;
	}
	if (!write_choice(self, id, axis_path, library_id, clean, problem, error))
		return FALSE;
	/* The folders that no mapping reached may be reached now. */
	if (!axis_compat_notify_retry_unmapped(self, AXIS_COMPAT_KIND_NAVIDROME, &count, &local))
		g_warning("compat: the rescan requests that no path mapping reached were not looked at again: %s",
			local->message);
	return TRUE;
}
