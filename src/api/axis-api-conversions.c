/*
 * axis-api-conversions.c - the API's operations on conversions: profiles,
 * trials, proving, the verdict of a folder no media server maps, runs, and
 * resuming the work
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * (add-conversion-api.)  Each operation calls the engine function its page
 * calls, with the actor "<maker> via API (<token>)", so every rule of the
 * page holds: a profile is edited by the same strict parser
 * (axis_profile_definition_parse()), a version is proven by
 * axis_conversions_prove() with the same checks of its trials, a standing
 * run needs a proven version, and a run replaces originals only when its
 * call says it understands that originals are deleted.  What a page asks a
 * person to tick, a call must say in a member that is true: played_them to
 * prove, accept_unknown to accept a verdict, confirm_replace to replace
 * originals.  No operation deletes a file, takes a path, or changes a
 * setting.
 */

#include "api/axis-api-private.h"

#include <string.h>

#include "compat/axis-compat.h"
#include "core/axis-error.h"
#include "core/axis-settings.h"
#include "compat/axis-compat-report.h"
#include "transcode/axis-conversion.h"
#include "transcode/axis-convert-picture.h"
#include "transcode/axis-conversion-run.h"
#include "transcode/axis-profile.h"
#include "transcode/axis-profile-store.h"

#define LIST_LIMIT 500

/* ── Errors of the engine, as the API's words ───────────────────── */

static void
engine_error(
	AxisApiCall  *call,
	const GError *error
){
	if (error == NULL) {
		axis_api_call_error(call, 500, "internal", "The request could not be answered.", NULL);
		return;
	}
	if (error->domain == AXIS_PROFILE_ERROR) {
		switch (error->code) {
		case AXIS_PROFILE_ERROR_NOT_FOUND:
			axis_api_call_error(call, 404, "not-found", error->message, NULL);
			return;
		case AXIS_PROFILE_ERROR_INVALID:
			axis_api_call_error(call, 400, "invalid", error->message, "definition");
			return;
		case AXIS_PROFILE_ERROR_CONFLICT:
		case AXIS_PROFILE_ERROR_MISMATCH:
			axis_api_call_error(call, 409, "conflict", error->message, NULL);
			return;
		default:
			axis_api_call_error(call, 409, "refused", error->message, NULL);
			return;
		}
	}
	if (error->domain == AXIS_CONVERSION_ERROR) {
		switch (error->code) {
		case AXIS_CONVERSION_ERROR_NOT_FOUND:
			axis_api_call_error(call, 404, "not-found", error->message, NULL);
			return;
		case AXIS_CONVERSION_ERROR_BUSY:
			axis_api_call_error(call, 409, "busy-later", error->message, NULL);
			return;
		case AXIS_CONVERSION_ERROR_STATE:
			axis_api_call_error(call, 409, "state", error->message, NULL);
			return;
		default:
			axis_api_call_error(call, 409, "refused", error->message, NULL);
			return;
		}
	}
	if (error->domain == AXIS_COMPAT_ERROR) {
		if (error->code == AXIS_COMPAT_ERROR_NOT_FOUND)
			axis_api_call_error(call, 404, "not-found", error->message, NULL);
		else
			axis_api_call_error(call, 409, "refused", error->message, NULL);
		return;
	}
	axis_api_call_busy(call, error);
}

/* ── Profiles ─────────────────────────────────────────────────── */

/* The profile of @id, with its current version; 404 answered when none. */
static AxisProfileInfo *
profile_of(
	AxisApiCall *call,
	gint64       id
){
	const AxisApiEngine *engine = axis_api_call_engine(call);
	g_autoptr(GPtrArray) profiles = NULL;
	g_autoptr(GError) error = NULL;
	AxisProfileInfo *found = NULL;
	AxisDbConn *conn;
	gboolean ok;
	guint i;

	conn = axis_db_pool_acquire(engine->pool, &error);
	if (conn == NULL) {
		axis_api_call_busy(call, error);
		return NULL;
	}
	ok = axis_profile_store_list(conn, TRUE, &profiles, &error);
	axis_db_pool_release(engine->pool, conn);
	if (!ok) {
		axis_api_call_busy(call, error);
		return NULL;
	}
	for (i = 0; i < profiles->len; i++) {
		AxisProfileInfo *info = g_ptr_array_index(profiles, i);

		if (info->id == id && info->current != NULL) {
			found = g_ptr_array_steal_index(profiles, i);
			break;
		}
	}
	/* The rest go with the array, which frees what it holds. */
	if (found == NULL)
		axis_api_call_error(call, 404, "not-found", "There is no such conversion profile.", "profile_id");
	return found;
}

static JsonNode *
definition_node(const AxisProfileRevision *rev)
{
	g_autoptr(JsonParser) parser = json_parser_new();

	if (rev == NULL || rev->text == NULL || !json_parser_load_from_data(parser, rev->text, -1, NULL) ||
	    !JSON_NODE_HOLDS_OBJECT(json_parser_get_root(parser)))
		return json_node_new(JSON_NODE_NULL);
	return json_node_copy(json_parser_get_root(parser));
}

static void
add_text(
	JsonBuilder *b,
	const gchar *name,
	const gchar *value
){
	json_builder_set_member_name(b, name);
	if (value != NULL)
		json_builder_add_string_value(b, value);
	else
		json_builder_add_null_value(b);
}

static void
add_time(
	JsonBuilder *b,
	const gchar *name,
	gint64       us
){
	json_builder_set_member_name(b, name);
	json_builder_add_value(b, axis_api_time_node(us > 0 ? us / G_USEC_PER_SEC : 0));
}

static void
add_int(
	JsonBuilder *b,
	const gchar *name,
	gint64       value
){
	json_builder_set_member_name(b, name);
	json_builder_add_int_value(b, value);
}

static void
add_bool(
	JsonBuilder *b,
	const gchar *name,
	gboolean     value
){
	json_builder_set_member_name(b, name);
	json_builder_add_boolean_value(b, value);
}

static void
build_profile(
	JsonBuilder           *b,
	const AxisProfileInfo *info
){
	const AxisProfileRevision *rev = info->current;
	g_autofree gchar *page = g_strdup_printf("/profiles/%s", info->slug);

	json_builder_begin_object(b);
	add_int(b, "id", info->id);
	add_text(b, "slug", info->slug);
	add_text(b, "name", rev->name);
	add_text(b, "kind", axis_profile_kind_to_string(info->kind));
	add_bool(b, "built_in", info->built_in);
	add_bool(b, "archived", info->archived);
	add_text(b, "copied_from", info->copied_from);
	add_int(b, "version", rev->number);
	add_bool(b, "proven", rev->unlocked);
	add_text(b, "proof_method", rev->proof_method);
	json_builder_set_member_name(b, "definition");
	json_builder_add_value(b, definition_node(rev));
	add_text(b, "unusable", rev->usable ? NULL : rev->unusable);
	add_text(b, "page", page);
	json_builder_end_object(b);
}

void
axis_api_op_list_profiles(AxisApiCall *call)
{
	const AxisApiEngine *engine = axis_api_call_engine(call);
	g_autoptr(GPtrArray) profiles = NULL;
	g_autoptr(GError) error = NULL;
	g_autoptr(JsonBuilder) b = json_builder_new();
	gboolean archived = axis_api_call_boolean(call, "archived", FALSE);
	AxisDbConn *conn;
	gboolean ok;
	guint i;

	conn = axis_db_pool_acquire(engine->pool, &error);
	if (conn == NULL) {
		axis_api_call_busy(call, error);
		return;
	}
	ok = axis_profile_store_list(conn, archived, &profiles, &error);
	axis_db_pool_release(engine->pool, conn);
	if (!ok) {
		axis_api_call_busy(call, error);
		return;
	}
	json_builder_begin_object(b);
	json_builder_set_member_name(b, "items");
	json_builder_begin_array(b);
	for (i = 0; i < profiles->len; i++) {
		const AxisProfileInfo *info = g_ptr_array_index(profiles, i);

		if (info->current != NULL)
			build_profile(b, info);
	}
	json_builder_end_array(b);
	json_builder_end_object(b);
	axis_api_call_answer(call, json_builder_get_root(b));
}

/* The trials of the current version, and what proving needs. */
static gboolean
proving_of(
	AxisApiCall           *call,
	const AxisProfileInfo *info,
	JsonBuilder           *b
){
	const AxisApiEngine *engine = axis_api_call_engine(call);
	g_autoptr(GPtrArray) rows = NULL;
	g_autoptr(GError) error = NULL;
	const AxisConversionTrialRevision *mine = NULL;
	guint i;

	json_builder_set_member_name(b, "proving");
	if (info->kind != AXIS_PROFILE_KIND_VIDEO || engine->conversions == NULL) {
		json_builder_add_null_value(b);
		return TRUE;
	}
	if (!axis_conversions_trial_revisions(engine->conversions, &rows, &error)) {
		axis_api_call_busy(call, error);
		return FALSE;
	}
	for (i = 0; i < rows->len && mine == NULL; i++) {
		const AxisConversionTrialRevision *row = g_ptr_array_index(rows, i);

		if (row->revision_id == info->current->id)
			mine = row;
	}
	json_builder_begin_object(b);
	add_int(b, "passed", mine != NULL ? mine->passed : 0);
	add_int(b, "against", mine != NULL ? mine->bad : 0);
	add_int(b, "set_aside", mine != NULL ? mine->set_aside : 0);
	add_bool(b, "proven", info->current->unlocked);
	{
		g_autofree gchar *page = g_strdup_printf("/conversions/prove/%" G_GINT64_FORMAT, info->current->id);

		add_text(b, "page", page);
	}
	json_builder_end_object(b);
	return TRUE;
}

void
axis_api_op_get_profile(AxisApiCall *call)
{
	g_autoptr(JsonBuilder) b = json_builder_new();
	AxisProfileInfo *info = profile_of(call, axis_api_call_integer(call, "profile_id", 0));

	if (info == NULL)
		return;
	json_builder_begin_object(b);
	json_builder_set_member_name(b, "profile");
	build_profile(b, info);
	if (!proving_of(call, info, b)) {
		axis_profile_info_free(info);
		return;
	}
	json_builder_end_object(b);
	axis_profile_info_free(info);
	axis_api_call_answer(call, json_builder_get_root(b));
}

/* Answers with the profile @slug as it is now. */
static void
answer_profile_slug(
	AxisApiCall *call,
	const gchar *slug
){
	const AxisApiEngine *engine = axis_api_call_engine(call);
	g_autoptr(GPtrArray) profiles = NULL;
	g_autoptr(GError) error = NULL;
	g_autoptr(JsonBuilder) b = json_builder_new();
	AxisDbConn *conn = axis_db_pool_acquire(engine->pool, &error);
	gboolean ok;
	guint i;

	if (conn == NULL) {
		axis_api_call_busy(call, error);
		return;
	}
	ok = axis_profile_store_list(conn, TRUE, &profiles, &error);
	axis_db_pool_release(engine->pool, conn);
	if (!ok) {
		axis_api_call_busy(call, error);
		return;
	}
	for (i = 0; i < profiles->len; i++) {
		const AxisProfileInfo *info = g_ptr_array_index(profiles, i);

		if (g_strcmp0(info->slug, slug) != 0 || info->current == NULL)
			continue;
		json_builder_begin_object(b);
		json_builder_set_member_name(b, "profile");
		build_profile(b, info);
		if (!proving_of(call, info, b))
			return;
		json_builder_end_object(b);
		axis_api_call_answer(call, json_builder_get_root(b));
		return;
	}
	axis_api_call_error(call, 500, "internal", "The profile was saved but cannot be read back.", NULL);
}

void
axis_api_op_copy_profile(AxisApiCall *call)
{
	const AxisApiEngine *engine = axis_api_call_engine(call);
	g_autoptr(GError) error = NULL;
	g_autofree gchar *created = NULL;
	g_autofree gchar *name = NULL;
	AxisProfileInfo *info = profile_of(call, axis_api_call_integer(call, "profile_id", 0));

	if (info == NULL)
		return;
	name = axis_profile_clean_text(axis_api_call_string(call, "name"), AXIS_PROFILE_NAME_MAX_CHARS, FALSE);
	if (name == NULL || *name == '\0') {
		axis_profile_info_free(info);
		axis_api_call_error(call, 400, "invalid", "A profile's name is one line of text.", "name");
		return;
	}
	if (!axis_profile_store_copy(engine->pool, info->slug, name, axis_api_call_actor(call), &created, &error)) {
		axis_profile_info_free(info);
		engine_error(call, error);
		return;
	}
	{
		g_autofree gchar *target = g_strdup_printf("profile %s copied to %s", info->slug, created);

		axis_api_call_set_target(call, target);
	}
	axis_profile_info_free(info);
	answer_profile_slug(call, created);
}

void
axis_api_op_edit_profile(AxisApiCall *call)
{
	const AxisApiEngine *engine = axis_api_call_engine(call);
	const gchar *text = axis_api_call_document(call, "definition");
	g_autoptr(GPtrArray) problems = axis_profile_problems_new();
	g_autoptr(GError) error = NULL;
	g_autofree gchar *name = NULL;
	g_autofree gchar *note = NULL;
	AxisProfileDefinition def;
	AxisProfileSaved saved;
	AxisProfileInfo *info = profile_of(call, axis_api_call_integer(call, "profile_id", 0));

	if (info == NULL)
		return;
	memset(&def, 0, sizeof(def));
	memset(&saved, 0, sizeof(saved));
	if (info->built_in) {
		axis_profile_info_free(info);
		axis_api_call_error(call, 409, "refused", "A built-in profile cannot be edited: copy it and edit the copy.",
			NULL);
		return;
	}
	if (!axis_profile_definition_parse(text, -1, &def, problems)) {
		g_autoptr(GString) all = g_string_new("The definition is refused:");
		guint i;

		for (i = 0; i < problems->len && i < 8; i++) {
			const AxisProfileProblem *problem = g_ptr_array_index(problems, i);

			g_string_append_printf(all, " %s%s%s", problem->field != NULL ? problem->field : "",
				problem->field != NULL ? ": " : "", problem->message);
		}
		axis_profile_info_free(info);
		axis_api_call_error(call, 400, "invalid", all->str, "definition");
		return;
	}
	if (axis_api_call_string(call, "name") != NULL)
		name = axis_profile_clean_text(axis_api_call_string(call, "name"), AXIS_PROFILE_NAME_MAX_CHARS, FALSE);
	else
		name = g_strdup(info->current->name);
	if (axis_api_call_string(call, "note") != NULL)
		note = axis_profile_clean_text(axis_api_call_string(call, "note"), AXIS_PROFILE_NOTE_MAX_CHARS, TRUE);
	if (!axis_profile_store_save(engine->pool, info->slug, (gint)axis_api_call_integer(call, "version", 0), &def, name,
	        note, axis_api_call_actor(call), &saved, problems, &error)) {
		axis_profile_info_free(info);
		if (error == NULL && problems->len > 0) {
			const AxisProfileProblem *problem = g_ptr_array_index(problems, 0);

			axis_api_call_error(call, 400, "invalid", problem->message, "definition");
			return;
		}
		engine_error(call, error);
		return;
	}
	{
		g_autofree gchar *target = g_strdup_printf("profile %s version %d", info->slug, saved.number);

		axis_api_call_set_target(call, target);
	}
	answer_profile_slug(call, info->slug);
	axis_profile_info_free(info);
}

/* ── Trials and proving ───────────────────────────────────────── */

static void
build_trial(
	JsonBuilder                *b,
	const AxisConversionRecord *r
){
	g_autofree gchar *page = g_strdup_printf("/conversions/%" G_GINT64_FORMAT, r->id);

	json_builder_begin_object(b);
	add_int(b, "id", r->id);
	add_int(b, "file_id", r->file_id);
	add_text(b, "library_folder", r->root_name);
	add_text(b, "file", r->rel_path);
	add_int(b, "version", r->revision_number);
	add_text(b, "state", r->state);
	add_text(b, "trial_state", r->trial_state);
	add_bool(b, "passed", r->all_passed);
	add_bool(b, "quick_checked", r->quick_checked);
	add_bool(b, "counts_against", r->counts_against);
	add_bool(b, "set_aside", r->set_aside_us > 0);
	add_int(b, "size_before_bytes", r->src_size);
	json_builder_set_member_name(b, "size_after_bytes");
	if (r->output_size > 0)
		json_builder_add_int_value(b, r->output_size);
	else
		json_builder_add_null_value(b);
	add_text(b, "result", r->result_text);
	add_time(b, "finished_at", r->finished_us);
	add_text(b, "page", page);
	json_builder_end_object(b);
}

void
axis_api_op_list_trials(AxisApiCall *call)
{
	const AxisApiEngine *engine = axis_api_call_engine(call);
	g_autoptr(GPtrArray) records = NULL;
	g_autoptr(GError) error = NULL;
	g_autoptr(JsonBuilder) b = json_builder_new();
	AxisProfileInfo *info = profile_of(call, axis_api_call_integer(call, "profile_id", 0));
	guint i;

	if (info == NULL)
		return;
	if (engine->conversions == NULL) {
		axis_profile_info_free(info);
		axis_api_call_busy(call, NULL);
		return;
	}
	if (!axis_conversions_list(engine->conversions, LIST_LIMIT, &records, &error)) {
		axis_profile_info_free(info);
		axis_api_call_busy(call, error);
		return;
	}
	json_builder_begin_object(b);
	add_int(b, "version", info->current->number);
	json_builder_set_member_name(b, "items");
	json_builder_begin_array(b);
	for (i = 0; i < records->len; i++) {
		const AxisConversionRecord *r = g_ptr_array_index(records, i);

		if (r->revision_id == info->current->id && g_strcmp0(r->outcome, "trial") == 0)
			build_trial(b, r);
	}
	json_builder_end_array(b);
	json_builder_end_object(b);
	axis_profile_info_free(info);
	axis_api_call_answer(call, json_builder_get_root(b));
}

void
axis_api_op_prove_profile(AxisApiCall *call)
{
	const AxisApiEngine *engine = axis_api_call_engine(call);
	GArray *trials = axis_api_call_ids(call, "trial_ids");
	g_autoptr(GError) error = NULL;
	AxisProfileInfo *info;

	/* What the page asks a person to tick: that they played the trial
	 * files on the devices that matter. */
	if (!axis_api_call_boolean(call, "played_them", FALSE)) {
		axis_api_call_error(call, 400, "invalid", "Proving says that a person played the trial files. Play them, "
			"then send played_them as true.", "played_them");
		return;
	}
	info = profile_of(call, axis_api_call_integer(call, "profile_id", 0));
	if (info == NULL)
		return;
	if (info->current->number != (gint)axis_api_call_integer(call, "version", 0)) {
		axis_profile_info_free(info);
		axis_api_call_error(call, 409, "conflict", "The profile's current version is not the one given. Read the "
			"profile again.", "version");
		return;
	}
	if (engine->conversions == NULL || trials == NULL) {
		axis_profile_info_free(info);
		axis_api_call_busy(call, NULL);
		return;
	}
	{
		g_autofree gchar *target = g_strdup_printf("profile %s version %d", info->slug, info->current->number);

		axis_api_call_set_target(call, target);
	}
	if (!axis_conversions_prove(engine->conversions, info->current->id, (const gint64 *)trials->data, trials->len,
	        axis_api_call_actor(call), &error)) {
		axis_profile_info_free(info);
		engine_error(call, error);
		return;
	}
	answer_profile_slug(call, info->slug);
	axis_profile_info_free(info);
}

/* ── Library folders and their verdicts ───────────────────────── */

/* FALSE: an error was answered. */
static gboolean
build_folders(
	AxisApiCall *call,
	JsonBuilder *b,
	gint64       only
){
	const AxisApiEngine *engine = axis_api_call_engine(call);
	g_autoptr(AxisDbResult) result = NULL;
	g_autoptr(GPtrArray) acceptances = NULL;
	g_autoptr(AxisCompatReport) report = NULL;
	g_autoptr(GError) error = NULL;
	guint i;
	guint j;

	/* The report once for the whole list: it is the costly part. */
	if (!axis_db_pool_exec(engine->pool, "SELECT id, name, media_type FROM library_root ORDER BY name, id", 0, NULL,
	        &result, &error) ||
	    (engine->compat != NULL && !axis_compat_folder_acceptances(engine->compat, &acceptances, &error)) ||
	    (engine->compat != NULL && !axis_compat_compute_report(engine->compat, &report, &error))) {
		axis_api_call_busy(call, error);
		return FALSE;
	}
	json_builder_begin_array(b);
	for (i = 0; i < axis_db_result_get_n_rows(result); i++) {
		gint64 id = 0;
		guint libraries = 0;

		axis_db_result_get_int64(result, i, 0, &id);
		if (only != 0 && id != only)
			continue;
		if (report != NULL)
			libraries = axis_compat_report_folder_libraries(report, id);
		json_builder_begin_object(b);
		add_int(b, "id", id);
		add_text(b, "name", axis_db_result_get_text(result, i, 1));
		add_text(b, "kind", axis_db_result_get_text(result, i, 2));
		add_int(b, "media_server_libraries", libraries);
		json_builder_set_member_name(b, "accepted_verdicts");
		json_builder_begin_array(b);
		for (j = 0; acceptances != NULL && j < acceptances->len; j++) {
			const AxisCompatFolderAcceptance *a = g_ptr_array_index(acceptances, j);

			if (a->root_id != id)
				continue;
			json_builder_begin_object(b);
			add_text(b, "profile", a->slug);
			add_int(b, "version", a->revision);
			add_bool(b, "counts", a->counts && libraries == 0);
			add_text(b, "accepted_by", a->accepted_by);
			add_time(b, "accepted_at", a->accepted_us);
			json_builder_end_object(b);
		}
		json_builder_end_array(b);
		json_builder_end_object(b);
	}
	json_builder_end_array(b);
	return TRUE;
}

void
axis_api_op_list_library_folders(AxisApiCall *call)
{
	g_autoptr(JsonBuilder) b = json_builder_new();

	json_builder_begin_object(b);
	json_builder_set_member_name(b, "items");
	if (!build_folders(call, b, 0))
		return;
	json_builder_end_object(b);
	axis_api_call_answer(call, json_builder_get_root(b));
}

static void
accept_or_withdraw(
	AxisApiCall *call,
	gboolean     accept
){
	const AxisApiEngine *engine = axis_api_call_engine(call);
	gint64 root = axis_api_call_integer(call, "root_id", 0);
	g_autoptr(GError) error = NULL;
	g_autoptr(JsonBuilder) b = json_builder_new();
	AxisProfileInfo *info;
	gboolean ok;

	if (accept && !axis_api_call_boolean(call, "accept_unknown", FALSE)) {
		axis_api_call_error(call, 400, "invalid", "Accepting says that you accept that nothing is known of this "
			"folder's players: send accept_unknown as true.", "accept_unknown");
		return;
	}
	if (engine->compat == NULL) {
		axis_api_call_busy(call, NULL);
		return;
	}
	info = profile_of(call, axis_api_call_integer(call, "profile_id", 0));
	if (info == NULL)
		return;
	{
		g_autofree gchar *target = g_strdup_printf("library folder %" G_GINT64_FORMAT ", profile %s", root, info->slug);

		axis_api_call_set_target(call, target);
	}
	ok = accept ? axis_compat_accept_folder(engine->compat, root, info->slug,
	                                        (gint)axis_api_call_integer(call, "version", 0), axis_api_call_actor(call),
	                                        &error) :
	              axis_compat_withdraw_folder(engine->compat, root, info->slug, &error);
	axis_profile_info_free(info);
	if (!ok) {
		engine_error(call, error);
		return;
	}
	json_builder_begin_object(b);
	json_builder_set_member_name(b, "library_folder");
	{
		g_autoptr(JsonBuilder) inner = json_builder_new();
		JsonNode *array;

		if (!build_folders(call, inner, root))
			return;
		array = json_builder_get_root(inner);
		if (array == NULL || !JSON_NODE_HOLDS_ARRAY(array) || json_array_get_length(json_node_get_array(array)) != 1) {
			if (array != NULL)
				json_node_unref(array);
			axis_api_call_error(call, 404, "not-found", "There is no such library folder.", "root_id");
			return;
		}
		json_builder_add_value(b, json_node_copy(json_array_get_element(json_node_get_array(array), 0)));
		json_node_unref(array);
	}
	json_builder_end_object(b);
	axis_api_call_answer(call, json_builder_get_root(b));
}

void
axis_api_op_accept_folder_verdict(AxisApiCall *call)
{
	accept_or_withdraw(call, TRUE);
}

void
axis_api_op_withdraw_folder_verdict(AxisApiCall *call)
{
	accept_or_withdraw(call, FALSE);
}

/* ── Runs ─────────────────────────────────────────────────────── */

static void
build_run(
	JsonBuilder                 *b,
	const AxisConversionRunInfo *run
){
	g_autofree gchar *page = g_strdup_printf("/conversions/runs/%" G_GINT64_FORMAT, run->id);

	json_builder_begin_object(b);
	add_int(b, "id", run->id);
	add_text(b, "profile", run->profile_slug);
	add_int(b, "version", run->revision_number);
	add_bool(b, "proven", run->proven);
	add_text(b, "scope", run->scope);
	add_text(b, "state", run->state);
	add_text(b, "outcome", run->outcome);
	add_bool(b, "standing", run->standing);
	add_int(b, "units", run->units);
	add_int(b, "files", run->files);
	add_int(b, "waiting", run->waiting);
	add_text(b, "list_text", run->list_text);
	add_text(b, "pause_text", run->pause_text);
	add_text(b, "wait_text", run->wait_text);
	add_time(b, "created_at", run->created_us);
	add_time(b, "started_at", run->started_us);
	add_time(b, "finished_at", run->finished_us);
	add_text(b, "page", page);
	json_builder_end_object(b);
}

static void
answer_run(
	AxisApiCall *call,
	gint64       run_id
){
	const AxisApiEngine *engine = axis_api_call_engine(call);
	g_autoptr(GError) error = NULL;
	g_autoptr(JsonBuilder) b = json_builder_new();
	AxisConversionRunInfo *info = NULL;

	if (!axis_conversion_runs_get(engine->runs, run_id, &info, &error)) {
		engine_error(call, error);
		return;
	}
	if (info == NULL) {
		axis_api_call_error(call, 404, "not-found", "There is no such conversion run.", "run_id");
		return;
	}
	json_builder_begin_object(b);
	json_builder_set_member_name(b, "run");
	build_run(b, info);
	json_builder_end_object(b);
	axis_conversion_run_info_free(info);
	axis_api_call_answer(call, json_builder_get_root(b));
}

void
axis_api_op_get_conversion_run(AxisApiCall *call)
{
	if (axis_api_call_engine(call)->runs == NULL) {
		axis_api_call_busy(call, NULL);
		return;
	}
	answer_run(call, axis_api_call_integer(call, "run_id", 0));
}

void
axis_api_op_plan_conversion_run(AxisApiCall *call)
{
	const AxisApiEngine *engine = axis_api_call_engine(call);
	const gchar *scope_text = axis_api_call_string(call, "scope");
	const gchar *order_text = axis_api_call_string(call, "order");
	GArray *roots = axis_api_call_ids(call, "root_ids");
	g_autoptr(GError) error = NULL;
	AxisConversionRunScope scope = AXIS_CONVERSION_RUN_MOVIES;
	AxisConversionRunOrder order = AXIS_CONVERSION_RUN_BY_SAVING;
	AxisProfileInfo *info;
	gint64 run_id = 0;
	gboolean created = FALSE;

	if (engine->runs == NULL) {
		axis_api_call_busy(call, NULL);
		return;
	}
	if (!axis_conversion_run_scope_from_string(scope_text, &scope) || scope == AXIS_CONVERSION_RUN_SERIES) {
		axis_api_call_error(call, 400, "invalid", "The scope is movies, tv or roots.", "scope");
		return;
	}
	if ((scope == AXIS_CONVERSION_RUN_ROOTS) != (roots != NULL && roots->len > 0)) {
		axis_api_call_error(call, 400, "invalid", "root_ids is given with the scope roots, and only then.", "root_ids");
		return;
	}
	if (order_text != NULL && !axis_conversion_run_order_from_string(order_text, &order)) {
		axis_api_call_error(call, 400, "invalid", "The order is saving, fullest_volume or size.", "order");
		return;
	}
	info = profile_of(call, axis_api_call_integer(call, "profile_id", 0));
	if (info == NULL)
		return;
	{
		g_autofree gchar *target = g_strdup_printf("profile %s, scope %s%s", info->slug, scope_text,
			axis_api_call_boolean(call, "standing", FALSE) ? ", standing" : "");

		axis_api_call_set_target(call, target);
	}
	if (!axis_conversion_runs_plan(engine->runs, scope, roots != NULL ? (const gint64 *)roots->data : NULL,
	        roots != NULL ? roots->len : 0, 0, info->current->id, FALSE, order,
	        axis_api_call_boolean(call, "standing", FALSE), axis_api_call_actor(call), &run_id, &created, &error)) {
		axis_profile_info_free(info);
		engine_error(call, error);
		return;
	}
	axis_profile_info_free(info);
	if (!created) {
		axis_api_call_error_id(call, 409, "exists", "The same run is planned already; its id is given.", run_id);
		return;
	}
	answer_run(call, run_id);
}

void
axis_api_op_start_conversion_run(AxisApiCall *call)
{
	const AxisApiEngine *engine = axis_api_call_engine(call);
	const gchar *outcome = axis_api_call_string(call, "outcome");
	gboolean replace = g_strcmp0(outcome, "replace") == 0;
	gint64 run_id = axis_api_call_integer(call, "run_id", 0);
	g_autoptr(GError) error = NULL;

	/* Replacing deletes originals: the token needs the scope that act never
	 * implies. */
	if (replace && !axis_api_scope_allows(axis_api_call_token(call)->scope, AXIS_API_SCOPE_REPLACE)) {
		axis_api_call_error(call, 403, "scope", "Replacing deletes originals: this token may not, since it lacks "
			"the scope \"Read, act and replace originals\".", "outcome");
		return;
	}
	/* What the page asks a person to tick before originals are deleted. */
	if (replace && !axis_api_call_boolean(call, "confirm_replace", FALSE)) {
		axis_api_call_error(call, 400, "invalid", "Replacing deletes originals once their conversions pass every "
			"check. Send confirm_replace as true to say that you understand.", "confirm_replace");
		return;
	}
	if (engine->runs == NULL) {
		axis_api_call_busy(call, NULL);
		return;
	}
	/* A paused run is resumed, as its page's Resume does, with the outcome
	 * it was started with: another outcome is refused, so that a resume
	 * never turns trials into replacements unasked. */
	{
		AxisConversionRunInfo *info = NULL;
		gboolean paused;

		if (!axis_conversion_runs_get(engine->runs, run_id, &info, &error)) {
			engine_error(call, error);
			return;
		}
		if (info == NULL) {
			axis_api_call_error(call, 404, "not-found", "There is no such conversion run.", "run_id");
			return;
		}
		paused = g_strcmp0(info->state, "paused") == 0;
		if (paused && g_strcmp0(info->outcome, replace ? "replace" : "trial") != 0) {
			axis_conversion_run_info_free(info);
			axis_api_call_error(call, 409, "state", "The paused run was started with the other outcome; resume it "
				"with that one.", "outcome");
			return;
		}
		axis_conversion_run_info_free(info);
		if (paused) {
			if (!axis_conversion_runs_resume(engine->runs, run_id, axis_api_call_actor(call), &error)) {
				engine_error(call, error);
				return;
			}
			answer_run(call, run_id);
			return;
		}
	}
	if (!axis_conversion_runs_start(engine->runs, run_id, replace ? AXIS_CONVERSION_REPLACE : AXIS_CONVERSION_TRIAL,
	        replace, axis_api_call_actor(call), &error)) {
		engine_error(call, error);
		return;
	}
	answer_run(call, run_id);
}

static void
pause_or_cancel(
	AxisApiCall *call,
	gboolean     cancel
){
	const AxisApiEngine *engine = axis_api_call_engine(call);
	gint64 run_id = axis_api_call_integer(call, "run_id", 0);
	g_autoptr(GError) error = NULL;
	gboolean ok;

	if (engine->runs == NULL) {
		axis_api_call_busy(call, NULL);
		return;
	}
	ok = cancel ? axis_conversion_runs_cancel(engine->runs, run_id, axis_api_call_actor(call), &error) :
	              axis_conversion_runs_pause(engine->runs, run_id, axis_api_call_actor(call), &error);
	if (!ok) {
		engine_error(call, error);
		return;
	}
	answer_run(call, run_id);
}

void
axis_api_op_pause_conversion_run(AxisApiCall *call)
{
	pause_or_cancel(call, FALSE);
}

void
axis_api_op_cancel_conversion_run(AxisApiCall *call)
{
	pause_or_cancel(call, TRUE);
}

/* ── A run's list, and taking out of it ───────────────────────── */

/* 404 answered, FALSE, when there is no run @run_id. */
static gboolean
run_exists(
	AxisApiCall *call,
	gint64       run_id
){
	const AxisApiEngine *engine = axis_api_call_engine(call);
	g_autoptr(GError) error = NULL;
	AxisConversionRunInfo *info = NULL;

	if (!axis_conversion_runs_get(engine->runs, run_id, &info, &error)) {
		engine_error(call, error);
		return FALSE;
	}
	if (info == NULL) {
		axis_api_call_error(call, 404, "not-found", "There is no such conversion run.", "run_id");
		return FALSE;
	}
	axis_conversion_run_info_free(info);
	return TRUE;
}

static void
add_int_or_null(
	JsonBuilder *b,
	const gchar *name,
	gint64       value,
	gboolean     known
){
	json_builder_set_member_name(b, name);
	if (known)
		json_builder_add_int_value(b, value);
	else
		json_builder_add_null_value(b);
}

void
axis_api_op_list_conversion_run_units(AxisApiCall *call)
{
	const AxisApiEngine *engine = axis_api_call_engine(call);
	gint64 run_id = axis_api_call_integer(call, "run_id", 0);
	g_autoptr(GPtrArray) units = NULL;
	g_autoptr(GError) error = NULL;
	g_autoptr(JsonBuilder) b = json_builder_new();
	gboolean more = FALSE;
	guint i;

	if (engine->runs == NULL) {
		axis_api_call_busy(call, NULL);
		return;
	}
	if (!run_exists(call, run_id))
		return;
	if (!axis_conversion_runs_units(engine->runs, run_id, (gint)axis_api_call_integer(call, "after", 0),
	        (guint)axis_api_call_integer(call, "limit", 100), &units, &more, &error)) {
		engine_error(call, error);
		return;
	}
	json_builder_begin_object(b);
	json_builder_set_member_name(b, "items");
	json_builder_begin_array(b);
	for (i = 0; i < units->len; i++) {
		const AxisConversionRunUnit *u = g_ptr_array_index(units, i);

		json_builder_begin_object(b);
		add_int(b, "position", u->position);
		add_text(b, "kind", u->kind);
		add_text(b, "title", u->title);
		add_int_or_null(b, "year", u->year, u->year > 0);
		add_text(b, "library_folder", u->root_name);
		add_text(b, "path", u->rel_path);
		add_int(b, "files", u->files);
		add_int(b, "size", u->bytes);
		add_int(b, "estimate", u->mid);
		add_bool(b, "taken_out", u->removed);
		add_bool(b, "beyond_cap", u->beyond_cap);
		add_int(b, "waiting", u->waiting);
		add_int(b, "asked", u->asked);
		add_int(b, "done", u->done);
		add_int(b, "skipped", u->skipped);
		add_int(b, "failed", u->failed);
		json_builder_end_object(b);
	}
	json_builder_end_array(b);
	add_bool(b, "more", more);
	json_builder_end_object(b);
	axis_api_call_answer(call, json_builder_get_root(b));
}

void
axis_api_op_list_conversion_run_files(AxisApiCall *call)
{
	const AxisApiEngine *engine = axis_api_call_engine(call);
	gint64 run_id = axis_api_call_integer(call, "run_id", 0);
	gint position = (gint)axis_api_call_integer(call, "position", 0);
	g_autoptr(GPtrArray) entries = NULL;
	g_autoptr(GError) error = NULL;
	g_autoptr(JsonBuilder) b = json_builder_new();
	AxisConversionRunUnit *unit = NULL;
	gboolean more = FALSE;
	guint i;

	if (engine->runs == NULL) {
		axis_api_call_busy(call, NULL);
		return;
	}
	if (!run_exists(call, run_id))
		return;
	if (!axis_conversion_runs_unit(engine->runs, run_id, position, &unit, &error)) {
		engine_error(call, error);
		return;
	}
	if (unit == NULL) {
		axis_api_call_error(call, 404, "not-found", "There is no such movie or series in this run.", "position");
		return;
	}
	axis_conversion_run_unit_free(unit);
	if (!axis_conversion_runs_entries(engine->runs, run_id, position, (gint)axis_api_call_integer(call, "after", 0),
	        (guint)axis_api_call_integer(call, "limit", 100), &entries, &more, &error)) {
		engine_error(call, error);
		return;
	}
	json_builder_begin_object(b);
	json_builder_set_member_name(b, "items");
	json_builder_begin_array(b);
	for (i = 0; i < entries->len; i++) {
		const AxisConversionRunEntry *e = g_ptr_array_index(entries, i);

		json_builder_begin_object(b);
		add_int(b, "id", e->id);
		add_int(b, "position", e->position);
		add_text(b, "path", e->rel_path != NULL ? e->rel_path : "");
		add_int_or_null(b, "season", e->season_number, e->season_number >= 0);
		add_int_or_null(b, "episode", e->episode_number, e->season_number >= 0 && e->episode_number >= 0);
		add_int(b, "size", e->size);
		add_int(b, "estimate", e->mid);
		add_text(b, "state", e->state);
		add_int_or_null(b, "conversion_id", e->conversion_id, e->conversion_id > 0);
		add_text(b, "reason", e->reason_text != NULL && e->reason_text[0] != '\0' ? e->reason_text : NULL);
		json_builder_end_object(b);
	}
	json_builder_end_array(b);
	add_bool(b, "more", more);
	json_builder_end_object(b);
	axis_api_call_answer(call, json_builder_get_root(b));
}

static gboolean
ids_hold(
	GArray *ids,
	gint64  value
){
	guint i;

	for (i = 0; ids != NULL && i < ids->len; i++) {
		if (g_array_index(ids, gint64, i) == value)
			return TRUE;
	}
	return FALSE;
}

/* Every unit of the run, in list order (AxisConversionRunUnit). */
static gboolean
all_units(
	AxisConversionRuns  *runs,
	gint64               run_id,
	GPtrArray          **out,
	GError             **error
){
	g_autoptr(GPtrArray) all = g_ptr_array_new_with_free_func((GDestroyNotify)axis_conversion_run_unit_free);
	gint after = 0;
	gboolean more = TRUE;

	while (more) {
		g_autoptr(GPtrArray) page = NULL;
		guint i;

		more = FALSE;
		if (!axis_conversion_runs_units(runs, run_id, after, 500, &page, &more, error))
			return FALSE;
		for (i = 0; i < page->len; i++) {
			AxisConversionRunUnit *u = g_ptr_array_index(page, i);

			after = MAX(after, u->position);
		}
		/* The page's units move to the whole list. */
		g_ptr_array_set_free_func(page, NULL);
		for (i = 0; i < page->len; i++)
			g_ptr_array_add(all, g_ptr_array_index(page, i));
		if (page->len == 0)
			break;
	}
	*out = g_steal_pointer(&all);
	return TRUE;
}

void
axis_api_op_take_out_of_conversion_run(AxisApiCall *call)
{
	const AxisApiEngine *engine = axis_api_call_engine(call);
	gint64 run_id = axis_api_call_integer(call, "run_id", 0);
	GArray *units = axis_api_call_ids(call, "units");
	GArray *files = axis_api_call_ids(call, "file_ids");
	GArray *keep = axis_api_call_ids(call, "keep_units");
	const gchar *actor = axis_api_call_actor(call);
	g_autoptr(GPtrArray) list = NULL;
	g_autoptr(GError) error = NULL;
	guint i;

	if (engine->runs == NULL) {
		axis_api_call_busy(call, NULL);
		return;
	}
	if ((units == NULL || units->len == 0) && (files == NULL || files->len == 0) && (keep == NULL || keep->len == 0)) {
		axis_api_call_error(call, 400, "invalid", "Name units, file_ids or keep_units.", NULL);
		return;
	}
	if (units != NULL && units->len > 0 && keep != NULL && keep->len > 0) {
		axis_api_call_error(call, 400, "invalid", "units and keep_units are not given together.", "keep_units");
		return;
	}
	if (!run_exists(call, run_id))
		return;
	{
		g_autofree gchar *target = g_strdup_printf("conversion run %" G_GINT64_FORMAT, run_id);

		axis_api_call_set_target(call, target);
	}
	if (!all_units(engine->runs, run_id, &list, &error)) {
		engine_error(call, error);
		return;
	}
	/* Every position named must be in the list before anything is taken
	 * out: a mistyped keep_units must never empty the run. */
	for (i = 0; units != NULL && i < units->len; i++) {
		gint64 want = g_array_index(units, gint64, i);
		gboolean found = FALSE;
		guint j;

		for (j = 0; j < list->len && !found; j++)
			found = ((AxisConversionRunUnit *)g_ptr_array_index(list, j))->position == want;
		if (!found) {
			axis_api_call_error(call, 404, "not-found", "A position named in units is not in the run's list.",
				"units");
			return;
		}
	}
	for (i = 0; keep != NULL && i < keep->len; i++) {
		gint64 want = g_array_index(keep, gint64, i);
		gboolean found = FALSE;
		guint j;

		for (j = 0; j < list->len && !found; j++)
			found = ((AxisConversionRunUnit *)g_ptr_array_index(list, j))->position == want;
		if (!found) {
			axis_api_call_error(call, 404, "not-found", "A position named in keep_units is not in the run's list; "
				"nothing was taken out.", "keep_units");
			return;
		}
	}
	for (i = 0; files != NULL && i < files->len; i++) {
		if (!axis_conversion_runs_remove_entry(engine->runs, run_id, g_array_index(files, gint64, i), actor, &error)) {
			engine_error(call, error);
			return;
		}
	}
	for (i = 0; i < list->len; i++) {
		const AxisConversionRunUnit *u = g_ptr_array_index(list, i);
		gboolean out = keep != NULL && keep->len > 0 ? !ids_hold(keep, u->position) : ids_hold(units, u->position);

		if (!out || u->removed)
			continue;
		if (!axis_conversion_runs_remove_unit(engine->runs, run_id, u->position, actor, &error)) {
			engine_error(call, error);
			return;
		}
	}
	answer_run(call, run_id);
}

/* ── The conversion settings ──────────────────────────────────── */

static const gchar *
type_word(AxisSettingType type)
{
	switch (type) {
	case AXIS_SETTING_BOOLEAN:
		return "boolean";
	case AXIS_SETTING_INTEGER:
		return "integer";
	case AXIS_SETTING_DECIMAL:
		return "decimal";
	case AXIS_SETTING_CHOICE:
		return "choice";
	case AXIS_SETTING_STRING_LIST:
		return "list";
	case AXIS_SETTING_DURATION:
		return "duration";
	case AXIS_SETTING_BYTE_SIZE:
		return "byte-size";
	default:
		return "text";
	}
}

const gchar *const axis_api_conversion_settable[] = {
	AXIS_CONVERSION_SETTING_PRESET,
	AXIS_CONVERSION_SETTING_ENCODER_ORDER,
	AXIS_CONVERSION_SETTING_ON_THIS_SERVER_THREADS,
	AXIS_CONVERSION_SETTING_CHECK_THREADS,
	AXIS_CONVERSION_SETTING_TRIAL_RETENTION,
	NULL
};

const gchar *const axis_api_conversion_page_only[] = {
	/* Programs the daemon runs: no input of the API names a path. */
	AXIS_CONVERSION_SETTING_FFMPEG,
	AXIS_CONVERSION_SETTING_FFPROBE,
	/* What guards an original before and after its replacement. */
	AXIS_CONVERSION_SETTING_QUICK_CHECKS,
	AXIS_CONVERSION_SETTING_SIMILARITY,
	AXIS_CONVERSION_SETTING_CONFIRM_WHOLE,
	AXIS_CONVERSION_SETTING_CHECKS_WHERE,
	AXIS_CONVERSION_SETTING_KEEP_ORIGINAL,
	AXIS_CONVERSION_SETTING_OTHER_OWNER,
	AXIS_CONVERSION_SETTING_NETWORK_FS,
	AXIS_CONVERSION_SETTING_MIN_FREE,
	AXIS_CONVERSION_SETTING_MIN_FREE_PERCENT,
	AXIS_CONVERSION_SETTING_LEFTOVER_GRACE,
	/* What a conversion may lose or leave out. */
	AXIS_CONVERSION_SETTING_ANY_PICTURE,
	AXIS_CONVERSION_SETTING_DROP_COVERS,
	AXIS_CONVERSION_SETTING_NO_CHECKS,
	AXIS_CONVERSION_SETTING_UNSURE,
	/* What holds work for a person. */
	AXIS_CONVERSION_SETTING_PROVE_TRIALS,
	AXIS_CONVERSION_SETTING_WAIT_AFTER_START,
	AXIS_CONVERSION_SETTING_RUN_QUIET,
	AXIS_CONVERSION_SETTING_RUN_PICKUP_LIMIT,
	AXIS_CONVERSION_SETTING_RUN_FAILURES,
	/* Whether this server converts at all. */
	AXIS_CONVERSION_SETTING_ON_THIS_SERVER,
	NULL
};

static gboolean
settable(const gchar *key)
{
	return key != NULL && g_strv_contains((const gchar *const *)axis_api_conversion_settable, key);
}

/* The conversion settings' declaration of @key, or NULL (and secrets are
 * none of the API's). */
static const AxisSettingInfo *
conversion_setting(const gchar *key)
{
	const AxisSettingInfo *table = axis_conversions_get_setting_table();
	guint i;

	for (i = 0; key != NULL && table[i].key != NULL; i++) {
		if (strcmp(table[i].key, key) == 0)
			return (table[i].flags & AXIS_SETTING_SECRET) != 0 ? NULL : &table[i];
	}
	return NULL;
}

static void
build_setting(
	JsonBuilder           *b,
	AxisSettings          *settings,
	const AxisSettingInfo *info
){
	g_autofree gchar *value = axis_settings_format(settings, info->key);
	g_autofree gchar *fallback = axis_settings_format_default(settings, info->key);
	guint i;

	json_builder_begin_object(b);
	add_text(b, "key", info->key);
	add_text(b, "label", info->label);
	add_text(b, "help", info->help);
	add_text(b, "type", type_word(info->type));
	add_text(b, "value", value != NULL ? value : "");
	add_text(b, "default", fallback != NULL ? fallback : "");
	add_bool(b, "set", axis_settings_is_set(settings, info->key));
	add_bool(b, "settable", settable(info->key));
	json_builder_set_member_name(b, "choices");
	json_builder_begin_array(b);
	for (i = 0; info->type == AXIS_SETTING_CHOICE && info->choices != NULL && info->choices[i] != NULL; i++)
		json_builder_add_string_value(b, info->choices[i]);
	json_builder_end_array(b);
	json_builder_end_object(b);
}

void
axis_api_op_list_conversion_settings(AxisApiCall *call)
{
	const AxisApiEngine *engine = axis_api_call_engine(call);
	const AxisSettingInfo *table = axis_conversions_get_setting_table();
	g_autoptr(JsonBuilder) b = json_builder_new();
	guint i;

	if (engine->settings == NULL) {
		axis_api_call_busy(call, NULL);
		return;
	}
	json_builder_begin_object(b);
	json_builder_set_member_name(b, "items");
	json_builder_begin_array(b);
	for (i = 0; table[i].key != NULL; i++) {
		if ((table[i].flags & AXIS_SETTING_SECRET) == 0)
			build_setting(b, engine->settings, &table[i]);
	}
	json_builder_end_array(b);
	json_builder_end_object(b);
	axis_api_call_answer(call, json_builder_get_root(b));
}

void
axis_api_op_set_conversion_setting(AxisApiCall *call)
{
	const AxisApiEngine *engine = axis_api_call_engine(call);
	const gchar *key = axis_api_call_string(call, "key");
	const gchar *value = axis_api_call_string(call, "value");
	const AxisSettingInfo *info = conversion_setting(key);
	g_autoptr(GError) error = NULL;
	g_autoptr(JsonBuilder) b = json_builder_new();

	if (engine->settings == NULL) {
		axis_api_call_busy(call, NULL);
		return;
	}
	if (info == NULL) {
		axis_api_call_error(call, 404, "not-found", "There is no conversion setting of that key.", "key");
		return;
	}
	axis_api_call_set_target(call, info->key);
	if (!settable(info->key)) {
		axis_api_call_error(call, 403, "page-only", "This setting guards originals, holds work for a person or "
			"names a program, and is changed on the Settings page only.", "key");
		return;
	}
	/* The settings' own check: the same as the Settings page's. */
	if (!axis_settings_set(engine->settings, info->key, value != NULL ? value : "", &error)) {
		if (error != NULL && error->domain == AXIS_ERROR && error->code == AXIS_ERROR_SETTING)
			axis_api_call_error(call, 400, "invalid", error->message, "value");
		else
			axis_api_call_busy(call, error);
		return;
	}
	g_message("audit: setting %s changed by %s", info->key, axis_api_call_actor(call));
	json_builder_begin_object(b);
	json_builder_set_member_name(b, "setting");
	build_setting(b, engine->settings, info);
	json_builder_end_object(b);
	axis_api_call_answer(call, json_builder_get_root(b));
}

/* ── The work ─────────────────────────────────────────────────── */

void
axis_api_op_resume_conversion_work(AxisApiCall *call)
{
	const AxisApiEngine *engine = axis_api_call_engine(call);
	g_autoptr(GError) error = NULL;
	g_autoptr(JsonBuilder) b = json_builder_new();
	gboolean was_held = FALSE;

	if (engine->conversions == NULL) {
		axis_api_call_busy(call, NULL);
		return;
	}
	/* Resuming restarts what waits; when that replaces originals (a
	 * replacing conversion in flight, or a replacing run that runs or
	 * waits for new files), the token needs the scope replace. */
	if (!axis_api_scope_allows(axis_api_call_token(call)->scope, AXIS_API_SCOPE_REPLACE)) {
		g_autoptr(AxisDbResult) result = NULL;
		gboolean replacing = FALSE;

		if (!axis_db_pool_exec(engine->pool, "SELECT EXISTS (SELECT 1 FROM conversion WHERE outcome = 'replace' AND "
		        "state IN ('queued', 'encoding', 'verifying', 'placing')) OR EXISTS (SELECT 1 FROM conversion_run "
		        "WHERE outcome = 'replace' AND state IN ('running', 'idle'))", 0, NULL, &result, &error)) {
			axis_api_call_busy(call, error);
			return;
		}
		axis_db_result_get_boolean(result, 0, 0, &replacing);
		if (replacing) {
			axis_api_call_error(call, 403, "scope", "Work that replaces originals waits: resuming it needs a token "
				"of the scope \"Read, act and replace originals\".", NULL);
			return;
		}
	}
	if (!axis_conversions_resume(engine->conversions, axis_api_call_actor(call), &was_held, &error)) {
		engine_error(call, error);
		return;
	}
	axis_api_call_set_target(call, "conversion work");
	json_builder_begin_object(b);
	add_bool(b, "was_held", was_held);
	json_builder_end_object(b);
	axis_api_call_answer(call, json_builder_get_root(b));
}
