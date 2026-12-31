/*
 * axis-api-titles.c - the API's operations that add a movie or a series:
 * add_movie and add_series
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * (add-title-api.)  For a service that takes and decides requests of its
 * own, such as Jellyseerr, and hands Axis what it approved.  The title is
 * named by its TMDb number and looked up with the details provider, as the
 * Radarr and Sonarr reading does; it is then placed by
 * axis_requests_add_decided(), the path an approval of one of Axis's own
 * requests takes, with the actor "<maker> via API (<token>)".  Neither
 * operation removes, narrows or replaces anything: a title Axis has keeps
 * its folder, profile and monitoring, and seasons are only switched on.
 */

#include "api/axis-api-private.h"

#include <string.h>

#include "meta/axis-meta.h"
#include "requests/axis-requests.h"

/* How long a call waits for the details provider (as the Radarr reading). */
#define LOOKUP_WAIT_MS 10000

/* The highest season number taken. */
#define SEASON_MAX 10000

/* Looks the title up; answers the call and returns %NULL when it cannot. */
static AxisMetaTitle *
title_of(
	AxisApiCall          *call,
	AxisMetaKind          kind,
	gint64                tmdb_id,
	AxisMetaTitleAnswer  *answer
){
	const AxisApiEngine *engine = axis_api_call_engine(call);
	g_autoptr(GError) error = NULL;
	g_autofree gchar *id = g_strdup_printf("%" G_GINT64_FORMAT, tmdb_id);
	const gchar *provider = engine->title_provider != NULL ? engine->title_provider : "tmdb";

	memset(answer, 0, sizeof(*answer));
	if (!axis_meta_lookup(engine->meta, provider, kind, id, LOOKUP_WAIT_MS, answer, &error)) {
		if (g_error_matches(error, AXIS_META_ERROR, AXIS_META_ERROR_NOT_FOUND))
			axis_api_call_error(call, 404, "not-found", kind == AXIS_META_KIND_FILM ? "TMDb has no film with that "
				"number." : "TMDb has no series with that number.", "tmdb_id");
		else
			axis_api_call_busy(call, error);
		return NULL;
	}
	if (answer->not_found || (answer->title != NULL && answer->title->kind != kind)) {
		axis_api_call_error(call, 404, "not-found", kind == AXIS_META_KIND_FILM ? "TMDb has no film with that "
			"number." : "TMDb has no series with that number.", "tmdb_id");
		return NULL;
	}
	if (answer->title == NULL || answer->title->id <= 0) {
		axis_api_call_error(call, 503, "busy", "The details provider did not answer in time: call again later.",
			NULL);
		return NULL;
	}
	return answer->title;
}

static gboolean
has_season(
	const AxisMetaTitle *title,
	gint                 number
){
	guint i;

	for (i = 0; title->seasons != NULL && i < title->seasons->len; i++) {
		const AxisMetaSeason *season = g_ptr_array_index(title->seasons, i);

		if (season->number == number)
			return TRUE;
	}
	return FALSE;
}

static gint
compare_ints(
	gconstpointer a,
	gconstpointer b
){
	gint x = *(const gint *)a;
	gint y = *(const gint *)b;

	return x < y ? -1 : x > y;
}

/* The seasons asked for, checked against the record, sorted and without a
 * number twice; every season but the specials when none were given.
 * Answers the call and returns %NULL when one is refused. */
static GArray *
seasons_of(
	AxisApiCall         *call,
	const AxisMetaTitle *title
){
	GArray *given = axis_api_call_ids(call, "seasons");
	GArray *seasons = g_array_new(FALSE, FALSE, sizeof(gint));
	guint i;

	if (given == NULL) {
		for (i = 0; title->seasons != NULL && i < title->seasons->len; i++) {
			const AxisMetaSeason *season = g_ptr_array_index(title->seasons, i);

			if (season->number > 0)
				g_array_append_val(seasons, season->number);
		}
	} else {
		for (i = 0; i < given->len; i++) {
			gint64 number = g_array_index(given, gint64, i);
			gint n = (gint)number;

			if (number < 0 || number > SEASON_MAX || !has_season(title, n)) {
				g_array_unref(seasons);
				axis_api_call_error(call, 400, "invalid", "A season number given is not one the series' record has.",
					"seasons");
				return NULL;
			}
			g_array_append_val(seasons, n);
		}
	}
	g_array_sort(seasons, compare_ints);
	for (i = 1; i < seasons->len; ) {
		if (g_array_index(seasons, gint, i) == g_array_index(seasons, gint, i - 1))
			g_array_remove_index(seasons, i);
		else
			i++;
	}
	return seasons;
}

static void
answer_title(
	AxisApiCall         *call,
	AxisRequestKind      kind,
	gint64               managed_id,
	const AxisMetaTitle *title,
	gint64               tmdb_id,
	gboolean             added,
	const GArray        *seasons
){
	g_autoptr(JsonBuilder) b = json_builder_new();
	g_autofree gchar *page = g_strdup_printf(kind == AXIS_REQUEST_SERIES ? "/series/%" G_GINT64_FORMAT :
		"/films/%" G_GINT64_FORMAT, managed_id);
	guint i;

	json_builder_begin_object(b);
	json_builder_set_member_name(b, "title");
	json_builder_begin_object(b);
	json_builder_set_member_name(b, "kind");
	json_builder_add_string_value(b, kind == AXIS_REQUEST_SERIES ? "series" : "movie");
	json_builder_set_member_name(b, "id");
	json_builder_add_int_value(b, managed_id);
	json_builder_set_member_name(b, "title_id");
	json_builder_add_int_value(b, title->id);
	json_builder_set_member_name(b, "tmdb_id");
	json_builder_add_int_value(b, tmdb_id);
	json_builder_set_member_name(b, "name");
	json_builder_add_string_value(b, title->title != NULL ? title->title : "");
	json_builder_set_member_name(b, "year");
	if (title->year > 0)
		json_builder_add_int_value(b, title->year);
	else
		json_builder_add_null_value(b);
	json_builder_set_member_name(b, "added");
	json_builder_add_boolean_value(b, added);
	json_builder_set_member_name(b, "seasons");
	json_builder_begin_array(b);
	for (i = 0; seasons != NULL && i < seasons->len; i++)
		json_builder_add_int_value(b, g_array_index(seasons, gint, i));
	json_builder_end_array(b);
	json_builder_set_member_name(b, "page");
	json_builder_add_string_value(b, page);
	json_builder_end_object(b);
	json_builder_end_object(b);
	axis_api_call_answer(call, json_builder_get_root(b));
}

static void
add_title(
	AxisApiCall      *call,
	AxisRequestKind   kind
){
	const AxisApiEngine *engine = axis_api_call_engine(call);
	AxisMetaKind meta_kind = kind == AXIS_REQUEST_SERIES ? AXIS_META_KIND_SERIES : AXIS_META_KIND_FILM;
	gint64 tmdb_id = axis_api_call_integer(call, "tmdb_id", 0);
	g_autoptr(GError) error = NULL;
	g_autoptr(GArray) seasons = NULL;
	g_autofree gchar *problem = NULL;
	g_autofree gchar *target = NULL;
	AxisMetaTitleAnswer answer;
	AxisMetaTitle *title;
	gint64 managed_id = 0;
	gboolean was_managed = FALSE;

	if (engine->requests == NULL || engine->meta == NULL) {
		axis_api_call_busy(call, NULL);
		return;
	}
	title = title_of(call, meta_kind, tmdb_id, &answer);
	if (title == NULL) {
		axis_meta_title_answer_clear(&answer);
		return;
	}
	if (kind == AXIS_REQUEST_SERIES) {
		seasons = seasons_of(call, title);
		if (seasons == NULL) {
			axis_meta_title_answer_clear(&answer);
			return;
		}
	}
	target = g_strdup_printf("%s tmdb:%" G_GINT64_FORMAT, kind == AXIS_REQUEST_SERIES ? "series" : "movie",
		tmdb_id);
	axis_api_call_set_target(call, target);
	if (!axis_requests_add_decided(engine->requests, kind, title->id, seasons, axis_api_call_actor(call),
	        &managed_id, &was_managed, &problem, &error)) {
		axis_meta_title_answer_clear(&answer);
		if (g_error_matches(error, AXIS_REQUESTS_ERROR, AXIS_REQUESTS_ERROR_KIND_OFF)) {
			axis_api_call_error(call, 409, "module-off", kind == AXIS_REQUEST_SERIES ? "The TV module is switched "
				"off." : "The Movies module is switched off.", NULL);
		} else if (g_error_matches(error, AXIS_REQUESTS_ERROR, AXIS_REQUESTS_ERROR_PLACEMENT)) {
			axis_api_call_error(call, 409, "needs-placement", kind == AXIS_REQUEST_SERIES ? "Set a library folder "
				"and a quality profile for requested series first (Requests, Where approved titles go)." :
				"Set a library folder and a quality profile for requested movies first (Requests, Where approved "
				"titles go).", NULL);
		} else {
			axis_api_call_busy(call, error);
		}
		return;
	}
	if (problem != NULL) {
		axis_meta_title_answer_clear(&answer);
		/* A module's sentence may name the title, which is text from
		 * outside Axis: it goes to the log, and the answer is Axis's own. */
		g_message("API: %s could not be added: %s", target, problem);
		axis_api_call_error(call, 409, "refused", kind == AXIS_REQUEST_SERIES ? "The TV module refused to add the "
			"series or one of its seasons; Axis's log says why." : "The Movies module refused to add the film; "
			"Axis's log says why.", NULL);
		return;
	}
	answer_title(call, kind, managed_id, title, tmdb_id, !was_managed, seasons);
	axis_meta_title_answer_clear(&answer);
}

void
axis_api_op_add_movie(AxisApiCall *call)
{
	add_title(call, AXIS_REQUEST_MOVIE);
}

void
axis_api_op_add_series(AxisApiCall *call)
{
	add_title(call, AXIS_REQUEST_SERIES);
}
