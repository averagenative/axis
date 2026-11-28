/*
 * axis-compat-accept.c - an administrator's acceptance of an unknown
 * playback verdict, for one conversion profile in one media server library
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * (accept-unknown-verdict.)  The acceptance is kept for exactly what a
 * verdict is worked out for: a library of a server (server_kind and key) and
 * a profile, given for the profile's current version.  The report reads it
 * back onto the library's verdict (axis-compat-verdicts.c), where it counts
 * only while the verdict is unknown and the version is the one accepted; the
 * gate of a replacement reads it from there through the root's verdict.
 * Nothing here ever lets risky through.
 */

#include "compat/axis-compat-report.h"

#include <string.h>

#include "compat/axis-compat-private.h"

gboolean
axis_compat_accept_unknown(
	AxisCompat   *self,
	const gchar  *library,
	const gchar  *target_id,
	gint          revision,
	const gchar  *user,
	guint        *unknown,
	GError      **error
){
	g_autoptr(AxisCompatReport) report = NULL;
	g_autoptr(AxisDbResult) result = NULL;
	g_autofree gchar *revision_text = NULL;
	g_autofree gchar *unknown_text = NULL;
	const AxisCompatLibraryReport *l;
	const AxisCompatTargetVerdict *tv;
	const gchar *params[6];

	g_return_val_if_fail(self != NULL, FALSE);

	if (unknown != NULL)
		*unknown = 0;
	if (user == NULL || user[0] == '\0' || strlen(user) > 200) {
		g_set_error_literal(error, AXIS_COMPAT_ERROR, AXIS_COMPAT_ERROR_INVALID,
			"An acceptance needs the administrator who gives it.");
		return FALSE;
	}
	/* The verdict as it is now: the acceptance is of what the person was
	 * shown, and of unknown only. */
	if (!axis_compat_compute_report(self, &report, error))
		return FALSE;
	l = axis_compat_report_find_library(report, library);
	tv = l != NULL && l->state == AXIS_MAP_MAPPED ? axis_compat_library_target(l, target_id) : NULL;
	if (tv == NULL) {
		g_set_error_literal(error, AXIS_COMPAT_ERROR, AXIS_COMPAT_ERROR_NOT_FOUND,
			"That media server library has no playback verdict for that conversion profile.");
		return FALSE;
	}
	if (tv->verdict == AXIS_VERDICT_RISKY) {
		g_set_error_literal(error, AXIS_COMPAT_ERROR, AXIS_COMPAT_ERROR_INVALID,
			"The verdict is risky now: a device was seen having the media server convert what this profile makes. "
			"Risky cannot be accepted.");
		return FALSE;
	}
	if (tv->verdict == AXIS_VERDICT_SAFE) {
		g_set_error_literal(error, AXIS_COMPAT_ERROR, AXIS_COMPAT_ERROR_INVALID,
			"The verdict is safe now: there is nothing to accept.");
		return FALSE;
	}
	if (tv->target.revision_id <= 0 || tv->target.revision != revision) {
		g_set_error_literal(error, AXIS_COMPAT_ERROR, AXIS_COMPAT_ERROR_INVALID,
			"The conversion profile's current version is not the one the page showed. Look at the verdict again.");
		return FALSE;
	}
	revision_text = g_strdup_printf("%" G_GINT64_FORMAT, tv->target.revision_id);
	unknown_text = g_strdup_printf("%u", tv->n_unknown);
	params[0] = l->server_kind;
	params[1] = l->key;
	params[2] = revision_text;
	params[3] = unknown_text;
	params[4] = user;
	params[5] = target_id;
	/* Written only while that version is still the profile's current one;
	 * the library's row must still be there (the foreign key). */
	if (!axis_db_pool_exec(self->pool,
	        "INSERT INTO compat_verdict_acceptance (server_kind, library_key, profile_id, revision_id, unknown_devices,"
	        " accepted_by)"
	        " SELECT $1::text, $2::text, p.id, $3::bigint, $4::integer, $5::text FROM conversion_profile p"
	        " WHERE p.slug = $6::text AND p.current_revision_id = $3::bigint"
	        " AND EXISTS (SELECT 1 FROM compat_library c WHERE c.server_kind = $1::text AND c.key = $2::text)"
	        " ON CONFLICT (server_kind, library_key, profile_id) DO UPDATE SET revision_id = EXCLUDED.revision_id,"
	        " unknown_devices = EXCLUDED.unknown_devices, accepted_by = EXCLUDED.accepted_by, accepted_at = now()",
	        6, params, &result, error))
		return FALSE;
	if (axis_db_result_get_affected_rows(result) == 0) {
		g_set_error_literal(error, AXIS_COMPAT_ERROR, AXIS_COMPAT_ERROR_INVALID,
			"The conversion profile or the media server library changed meanwhile. Look at the verdict again.");
		return FALSE;
	}
	if (unknown != NULL)
		*unknown = tv->n_unknown;
	return TRUE;
}

gboolean
axis_compat_withdraw_acceptance(
	AxisCompat   *self,
	const gchar  *library,
	const gchar  *target_id,
	GError      **error
){
	g_autoptr(AxisDbResult) result = NULL;
	g_autofree gchar *kind = NULL;
	g_autofree gchar *key = NULL;
	const gchar *params[3];

	g_return_val_if_fail(self != NULL, FALSE);

	if (target_id == NULL || !axis_compat_handle_split(library, &kind, &key)) {
		g_set_error_literal(error, AXIS_COMPAT_ERROR, AXIS_COMPAT_ERROR_NOT_FOUND, "There is no such acceptance.");
		return FALSE;
	}
	params[0] = kind;
	params[1] = key;
	params[2] = target_id;
	if (!axis_db_pool_exec(self->pool,
	        "DELETE FROM compat_verdict_acceptance a USING conversion_profile p"
	        " WHERE p.id = a.profile_id AND a.server_kind = $1::text AND a.library_key = $2::text AND p.slug = $3::text",
	        3, params, &result, error))
		return FALSE;
	if (axis_db_result_get_affected_rows(result) == 0) {
		g_set_error_literal(error, AXIS_COMPAT_ERROR, AXIS_COMPAT_ERROR_NOT_FOUND, "There is no such acceptance.");
		return FALSE;
	}
	return TRUE;
}
