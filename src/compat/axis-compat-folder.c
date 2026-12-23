/*
 * axis-compat-folder.c - an administrator's acceptance of the unknown
 * playback verdict of a library folder that no media server library maps
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * (add-conversion-api, design.md "A folder no media server maps".)  A
 * folder's verdict is worked out from the media server libraries mapped to
 * it (axis-compat-verdicts.c), and an acceptance of an unknown verdict is
 * kept for one of those libraries (axis-compat-accept.c).  A folder that no
 * library maps has nothing behind its verdict: unknown, with nothing to
 * accept.  This file keeps the one acceptance such a folder can have: for a
 * profile, given for its current version, and counted only while no
 * library maps the folder.  The gate of a replacement asks for it only then
 * (web/axis-web-conversions.c, axis_web_conversions_compat_verdict()), so
 * that a folder a library maps is judged by its libraries alone, and risky
 * is never passed.
 */

#include "compat/axis-compat-report.h"

#include <string.h>

#include "compat/axis-compat-private.h"
#include "storage/axis-storage.h"
#include "transcode/axis-estimate-target.h"
#include "transcode/axis-profile-store.h"

guint
axis_compat_report_folder_libraries(
	const AxisCompatReport *report,
	gint64                  root_id
){
	guint seen = 0;
	guint i;

	g_return_val_if_fail(report != NULL, 0);

	for (i = 0; report->libraries != NULL && i < report->libraries->len; i++) {
		const AxisCompatLibraryReport *library = g_ptr_array_index(report->libraries, i);
		guint t;

		for (t = 0; library->root_ids != NULL && t < library->root_ids->len; t++) {
			if (g_array_index(library->root_ids, gint64, t) == root_id) {
				seen++;
				break;
			}
		}
	}
	return seen;
}

gboolean
axis_compat_folder_mapped(
	AxisCompat  *self,
	gint64       root_id,
	guint       *libraries,
	GError     **error
){
	g_autoptr(AxisCompatReport) report = NULL;

	g_return_val_if_fail(self != NULL && libraries != NULL, FALSE);

	*libraries = 0;
	/* From what is stored, whatever the module's state: switching it off
	 * must not make a mapped folder look unmapped. */
	if (!axis_compat_compute_report(self, &report, error))
		return FALSE;
	*libraries = axis_compat_report_folder_libraries(report, root_id);
	return TRUE;
}

gboolean
axis_compat_accept_folder(
	AxisCompat   *self,
	gint64        root_id,
	const gchar  *target_id,
	gint          revision,
	const gchar  *user,
	GError      **error
){
	g_autoptr(AxisDbResult) root = NULL;
	g_autoptr(AxisDbResult) result = NULL;
	g_autoptr(AxisProfileRevision) current = NULL;
	g_autofree gchar *root_text = g_strdup_printf("%" G_GINT64_FORMAT, root_id);
	g_autofree gchar *revision_text = NULL;
	const gchar *params[4];
	AxisMediaType type;
	AxisDbConn *conn;
	guint libraries = 0;
	gboolean ok;

	g_return_val_if_fail(self != NULL, FALSE);

	if (user == NULL || user[0] == '\0' || strlen(user) > 200) {
		g_set_error_literal(error, AXIS_COMPAT_ERROR, AXIS_COMPAT_ERROR_INVALID,
			"An acceptance needs the administrator who gives it.");
		return FALSE;
	}
	params[0] = root_text;
	if (!axis_db_pool_exec(self->pool, "SELECT media_type FROM library_root WHERE id = $1::bigint", 1, params, &root,
	        error))
		return FALSE;
	if (axis_db_result_get_n_rows(root) == 0 ||
	    !axis_media_type_from_string(axis_db_result_get_text(root, 0, 0), &type)) {
		g_set_error_literal(error, AXIS_COMPAT_ERROR, AXIS_COMPAT_ERROR_NOT_FOUND, "There is no such library folder.");
		return FALSE;
	}
	conn = axis_db_pool_acquire(self->pool, error);
	if (conn == NULL)
		return FALSE;
	ok = axis_profile_store_current(conn, target_id, &current, error);
	axis_db_pool_release(self->pool, conn);
	if (!ok)
		return FALSE;
	if (current == NULL || !current->usable || current->archived ||
	    (current->def.libraries & AXIS_TARGET_ROOT(type)) == 0) {
		g_set_error_literal(error, AXIS_COMPAT_ERROR, AXIS_COMPAT_ERROR_NOT_FOUND,
			"That conversion profile does not exist, or does not apply to this library folder.");
		return FALSE;
	}
	if (current->number != revision) {
		g_set_error_literal(error, AXIS_COMPAT_ERROR, AXIS_COMPAT_ERROR_INVALID,
			"The conversion profile's current version is not the one that was shown. Look at it again.");
		return FALSE;
	}
	/* Only a folder no media server library maps: one that a library maps
	 * is judged by its libraries, and accepted there. */
	if (!axis_compat_folder_mapped(self, root_id, &libraries, error))
		return FALSE;
	if (libraries > 0) {
		g_set_error_literal(error, AXIS_COMPAT_ERROR, AXIS_COMPAT_ERROR_INVALID,
			"A media server library maps this library folder: its playback verdict decides, and is accepted on "
			"Player compatibility, Playback verdicts.");
		return FALSE;
	}
	revision_text = g_strdup_printf("%" G_GINT64_FORMAT, current->id);
	params[1] = target_id;
	params[2] = revision_text;
	params[3] = user;
	/* Written only while that version is still the profile's current one. */
	if (!axis_db_pool_exec(self->pool,
	        "INSERT INTO compat_folder_acceptance (root_id, profile_id, revision_id, accepted_by)"
	        " SELECT $1::bigint, p.id, $3::bigint, $4::text FROM conversion_profile p"
	        " WHERE p.slug = $2::text AND p.current_revision_id = $3::bigint"
	        " AND EXISTS (SELECT 1 FROM library_root r WHERE r.id = $1::bigint)"
	        " ON CONFLICT (root_id, profile_id) DO UPDATE SET revision_id = EXCLUDED.revision_id,"
	        " accepted_by = EXCLUDED.accepted_by, accepted_at = now()",
	        4, params, &result, error))
		return FALSE;
	if (axis_db_result_get_affected_rows(result) == 0) {
		g_set_error_literal(error, AXIS_COMPAT_ERROR, AXIS_COMPAT_ERROR_INVALID,
			"The conversion profile or the library folder changed meanwhile. Look at it again.");
		return FALSE;
	}
	return TRUE;
}

gboolean
axis_compat_withdraw_folder(
	AxisCompat   *self,
	gint64        root_id,
	const gchar  *target_id,
	GError      **error
){
	g_autoptr(AxisDbResult) result = NULL;
	g_autofree gchar *root_text = g_strdup_printf("%" G_GINT64_FORMAT, root_id);
	const gchar *params[2];

	g_return_val_if_fail(self != NULL, FALSE);

	if (target_id == NULL) {
		g_set_error_literal(error, AXIS_COMPAT_ERROR, AXIS_COMPAT_ERROR_NOT_FOUND, "There is no such acceptance.");
		return FALSE;
	}
	params[0] = root_text;
	params[1] = target_id;
	if (!axis_db_pool_exec(self->pool,
	        "DELETE FROM compat_folder_acceptance a USING conversion_profile p"
	        " WHERE p.id = a.profile_id AND a.root_id = $1::bigint AND p.slug = $2::text",
	        2, params, &result, error))
		return FALSE;
	if (axis_db_result_get_affected_rows(result) == 0) {
		g_set_error_literal(error, AXIS_COMPAT_ERROR, AXIS_COMPAT_ERROR_NOT_FOUND, "There is no such acceptance.");
		return FALSE;
	}
	return TRUE;
}

static gchar *
words_of(
	const gchar *who,
	gint64       when_us
){
	g_autoptr(GDateTime) when = g_date_time_new_from_unix_utc(when_us / G_USEC_PER_SEC);
	g_autofree gchar *day = when != NULL ? g_date_time_format(when, "%Y-%m-%d") : g_strdup("an unknown day");

	return g_strdup_printf("%s on %s, for a library folder no media server maps", who, day);
}

gboolean
axis_compat_folder_accepted(
	AxisCompat   *self,
	gint64        root_id,
	const gchar  *target_id,
	gchar       **accepted,
	GError      **error
){
	g_autoptr(AxisDbResult) result = NULL;
	g_autofree gchar *root_text = g_strdup_printf("%" G_GINT64_FORMAT, root_id);
	const gchar *params[2];
	gint64 when = 0;

	g_return_val_if_fail(self != NULL && accepted != NULL, FALSE);

	*accepted = NULL;
	if (target_id == NULL)
		return TRUE;
	params[0] = root_text;
	params[1] = target_id;
	/* It counts for the profile's current version alone. */
	if (!axis_db_pool_exec(self->pool,
	        "SELECT a.accepted_by, (extract(epoch FROM a.accepted_at) * 1000000)::bigint"
	        " FROM compat_folder_acceptance a JOIN conversion_profile p ON p.id = a.profile_id"
	        " WHERE a.root_id = $1::bigint AND p.slug = $2::text AND a.revision_id = p.current_revision_id",
	        2, params, &result, error))
		return FALSE;
	if (axis_db_result_get_n_rows(result) == 0)
		return TRUE;
	axis_db_result_get_int64(result, 0, 1, &when);
	*accepted = words_of(axis_db_result_get_text(result, 0, 0), when);
	return TRUE;
}

void
axis_compat_folder_acceptance_free(AxisCompatFolderAcceptance *acceptance)
{
	if (acceptance == NULL)
		return;
	g_free(acceptance->root_name);
	g_free(acceptance->slug);
	g_free(acceptance->accepted_by);
	g_free(acceptance);
}

gboolean
axis_compat_folder_acceptances(
	AxisCompat   *self,
	GPtrArray   **acceptances,
	GError      **error
){
	g_autoptr(AxisDbResult) result = NULL;
	guint i;

	g_return_val_if_fail(self != NULL && acceptances != NULL, FALSE);

	*acceptances = NULL;
	if (!axis_db_pool_exec(self->pool,
	        "SELECT a.root_id, r.name, p.slug, v.number, a.revision_id = p.current_revision_id, a.accepted_by,"
	        " (extract(epoch FROM a.accepted_at) * 1000000)::bigint"
	        " FROM compat_folder_acceptance a JOIN conversion_profile p ON p.id = a.profile_id"
	        " JOIN conversion_profile_revision v ON v.id = a.revision_id JOIN library_root r ON r.id = a.root_id"
	        " ORDER BY r.name, p.slug", 0, NULL, &result, error))
		return FALSE;
	*acceptances = g_ptr_array_new_with_free_func((GDestroyNotify)axis_compat_folder_acceptance_free);
	for (i = 0; i < axis_db_result_get_n_rows(result); i++) {
		AxisCompatFolderAcceptance *a = g_new0(AxisCompatFolderAcceptance, 1);
		gint64 number = 0;

		axis_db_result_get_int64(result, i, 0, &a->root_id);
		a->root_name = g_strdup(axis_db_result_get_text(result, i, 1));
		a->slug = g_strdup(axis_db_result_get_text(result, i, 2));
		axis_db_result_get_int64(result, i, 3, &number);
		a->revision = (gint)number;
		axis_db_result_get_boolean(result, i, 4, &a->counts);
		a->accepted_by = g_strdup(axis_db_result_get_text(result, i, 5));
		axis_db_result_get_int64(result, i, 6, &a->accepted_us);
		g_ptr_array_add(*acceptances, a);
	}
	return TRUE;
}
