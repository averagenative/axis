/*
 * axis-music-web-tags-choose.c - Tag plans: what a person chooses about an
 * album's plan
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 *   POST /music/tags/albums/:id/keep      "Keep as it is" on a field, and
 *                                         "Stop keeping" (group=, keep=yes or
 *                                         no)
 *   POST /music/tags/albums/:id/let       "Write it too" on a value of a song
 *                                         whose length is not its track's, and
 *                                         "Keep as it is" there (file=, field=,
 *                                         let=yes or no)
 *   POST /music/tags/albums/:id/back      "Undo it too" on a
 *                                         value that changed since the run that
 *                                         the plan undoes, and "Keep as it is
 *                                         now" (file=, field=, back=yes or no)
 *   POST /music/tags/albums/:id/skip      "Skip this album", and "Stop skipping
 *                                         this album" (skip=yes or no)
 *
 * (add-music-module, stage 6, task 8.5; design.md section 13, An album's
 * plan.)  Each is an administrator's, stores the choice
 * (axis-music-fix-choose.c) and writes no file.  After all but the last the album
 * is compared again, as by a press on Compare again: not while a running
 * comparison has it.
 */

#include "modules/music/axis-music-private.h"

#include <string.h>

#include "web/axis-web-auth-private.h"
#include "web/axis-web-place.h"
#include "web/axis-web-private.h"
#include "web/axis-web-storage-private.h"
#include "web/axis-web-titles.h"

#define ID G_GINT64_FORMAT

typedef enum { CHOOSE_KEEP, CHOOSE_LET, CHOOSE_SKIP, CHOOSE_BACK } Choice;

typedef struct
{
	Choice             choice;
	gint64             album;
	gboolean           yes;
	guint              group;
	gint64             file;	/* music_tag_file */
	gchar             *field;
	gchar             *user;
	guint              page;	/* where the person was: the page, and the file on it */
	gint               row;		/* or -1 */
	gboolean           changed;
	gboolean           skipped;	/* refused: the album is skipped */
	AxisMusicFixAsked  asked;
	GError            *error;
} ChooseWork;

static void
choose_work_free(gpointer data)
{
	ChooseWork *work = data;

	g_free(work->field);
	g_free(work->user);
	g_clear_error(&work->error);
	g_free(work);
}

static gint64
number_of(const gchar *text)
{
	guint64 value = 0;

	if (text == NULL || text[0] == '\0' || strlen(text) > 18 ||
	    !g_ascii_string_to_unsigned(text, 10, 0, G_MAXINT64, &value, NULL))
		return 0;
	return (gint64)value;
}

static void
choose_run(
	AxisMusic *self,
	gpointer   data
){
	ChooseWork *work = data;
	g_autoptr(AxisDbResult) skipped = NULL;
	g_autofree gchar *id = g_strdup_printf("%" ID, work->album);
	const gchar *params[1] = { id };
	gint64 plan = 0;

	if (work->choice == CHOOSE_BACK) {
		g_autoptr(AxisDbResult) source = NULL;
		gint64 run = 0;
		gint64 row = 0;

		/* (Before the choice: the plan can be replaced any moment.) */
		if (!axis_db_pool_exec(self->pool, "SELECT s.run_id, s.id FROM music_tag_album a JOIN music_tag_album s ON s.id ="
		        " a.undoes WHERE a.album_id = $1::bigint AND a.state = 'planned' ORDER BY a.id DESC LIMIT 1", 1, params, &source,
		        &work->error) ||
		    !axis_music_fix_back(self, work->album, work->file, work->field, work->yes, work->user, &work->changed,
		        &work->error) || !work->changed || axis_db_result_get_n_rows(source) == 0)
			return;
		(void)axis_db_result_get_int64(source, 0, 0, &run);
		(void)axis_db_result_get_int64(source, 0, 1, &row);
		(void)axis_music_fix_values_ask(self, run, row, work->user, &plan, &work->asked, &work->error);
		return;
	}
	if (work->choice == CHOOSE_SKIP) {
		(void)axis_music_fix_skip(self, work->album, work->yes, work->user, &work->changed, &work->error);
		return;
	}
	/* (A skipped album that is compared loses the plan it has.) */
	if (!axis_db_pool_exec(self->pool, "SELECT 1 FROM music_album WHERE id = $1::bigint AND tags_skipped", 1, params,
	        &skipped, &work->error))
		return;
	work->skipped = axis_db_result_get_n_rows(skipped) > 0;
	if (work->skipped)
		return;
	if (!(work->choice == CHOOSE_KEEP ? axis_music_fix_keep(self, work->album, (AxisMusicFixGroup)work->group, work->yes,
	        work->user, &work->changed, &work->error) : axis_music_fix_let(self, work->album, work->file, work->field,
	        work->yes, work->user, &work->changed, &work->error)) || !work->changed)
		return;
	(void)axis_music_fix_plan_ask(self, AXIS_MUSIC_FIX_SCOPE_ALBUM, work->album, work->user, &plan, &work->asked,
		&work->error);
}

static HtmxResponse *
choose_done(
	AxisMusic   *self,
	HtmxRequest *request,
	gpointer     data
){
	ChooseWork *work = data;
	g_autofree gchar *location = work->page > 1 ? g_strdup_printf("/music/tags/albums/%" ID "?page=%u", work->album,
		work->page) : g_strdup_printf("/music/tags/albums/%" ID, work->album);
	g_autofree gchar *place = work->row >= 0 ? g_strdup_printf("file-%d", work->row) : NULL;

	(void)self;
	if (work->error != NULL && work->error->domain == AXIS_MUSIC_ERROR &&
	    work->error->code == AXIS_MUSIC_ERROR_NOT_FOUND)
		return axis_web_error_respond(request, 404, "Not changed", work->error->message);
	if (work->error != NULL && work->error->domain == AXIS_MUSIC_ERROR)
		return axis_web_error_respond(request, 409, work->changed ? "Saved, and not compared" : "Not changed",
			work->error->message);
	if (work->error != NULL)
		return axis_web_internal_error(request, work->error);
	if (work->skipped)
		return axis_web_error_respond(request, 409, "Not changed", "This album is skipped. Select Stop skipping this album "
			"first, and then choose what to keep.");
	if (work->changed && work->choice == CHOOSE_SKIP)
		axis_web_storage_audit(request, "tags of album %" ID ": %s", work->album, work->yes ? "skipped" :
			"no longer skipped");
	else if (work->changed && work->choice == CHOOSE_KEEP)
		axis_web_storage_audit(request, "tags of album %" ID ": %s %s", work->album, axis_music_fix_group_name(work->group),
			work->yes ? "kept" : "no longer kept");
	else if (work->changed && work->choice == CHOOSE_BACK)
		axis_web_storage_audit(request, "tags of album %" ID ": the old %s of file %" ID " %s", work->album, work->field,
			work->file, work->yes ? "goes back" : "stays out");
	else if (work->changed)
		axis_web_storage_audit(request, "tags of album %" ID ": %s of file %" ID " %s", work->album, work->field, work->file,
			work->yes ? "may be written" : "kept");
	return axis_web_place_redirect(request, location, !work->changed ? "chosen-already" : work->choice == CHOOSE_SKIP ?
		(work->yes ? "skipped" : "not-skipped") : work->asked == AXIS_MUSIC_FIX_ASKED_STARTED ? "chosen" : "chosen-later",
		place);
}

/* "yes" and "no" are the forms' own words: anything else changes nothing. */
static gboolean
yes_or_no(
	HtmxRequest *request,
	const gchar *name,
	gboolean    *yes
){
	const gchar *value = htmx_request_get_form_value(request, name);

	*yes = g_strcmp0(value, "yes") == 0;
	return *yes || g_strcmp0(value, "no") == 0;
}

static HtmxResponse *
handle(
	HtmxRequest *request,
	GHashTable  *params,
	AxisMusic   *self,
	Choice       choice
){
	static const gchar *const names[] = { "keep", "let", "skip", "back" };
	const gchar *user = axis_web_request_get_username(request);
	const gchar *row = htmx_request_get_form_value(request, "row");
	const gchar *group = htmx_request_get_form_value(request, "group");
	const gchar *field = htmx_request_get_form_value(request, "field");
	const gint64 album = number_of(params != NULL ? g_hash_table_lookup(params, "id") : NULL);
	const gint64 file = number_of(htmx_request_get_form_value(request, "file"));
	gboolean yes = FALSE;
	ChooseWork *work;
	guint g;

	if (album <= 0)
		return axis_web_error_respond(request, 404, "Not found", "There is nothing at this address.");
	for (g = 0; g < AXIS_MUSIC_FIX_N_GROUPS && g_strcmp0(group, axis_music_fix_group_name(g)) != 0; g++)
		;
	if (!yes_or_no(request, names[choice], &yes) || (choice == CHOOSE_KEEP && g == AXIS_MUSIC_FIX_N_GROUPS) ||
	    (choice == CHOOSE_LET && (file <= 0 || axis_music_fix_own_field(field) == 0)) ||
	    (choice == CHOOSE_BACK && (file <= 0 || field == NULL || axis_music_fix_field_words(field) == NULL)))
		return axis_web_error_respond(request, 400, "Not changed", "Open the album's plan again, and choose there.");
	work = g_new0(ChooseWork, 1);
	work->choice = choice;
	work->album = album;
	work->yes = yes;
	work->group = g;
	work->file = file;
	work->field = g_strdup(field);
	work->user = g_strdup(user != NULL && user[0] != '\0' ? user : "an administrator");
	work->page = (guint)MIN(number_of(htmx_request_get_form_value(request, "page")), (gint64)AXIS_WEB_LIST_PAGE_MAX);
	work->row = row != NULL ? (gint)MIN(number_of(row), (gint64)99) : -1;
	return axis_music_web_dispatch(self, request, choose_run, choose_done, work, choose_work_free);
}

static HtmxResponse *
handle_keep(HtmxRequest *request, GHashTable *params, gpointer user_data)
{
	return handle(request, params, user_data, CHOOSE_KEEP);
}

static HtmxResponse *
handle_let(HtmxRequest *request, GHashTable *params, gpointer user_data)
{
	return handle(request, params, user_data, CHOOSE_LET);
}

static HtmxResponse *
handle_skip(HtmxRequest *request, GHashTable *params, gpointer user_data)
{
	return handle(request, params, user_data, CHOOSE_SKIP);
}

static HtmxResponse *
handle_back(HtmxRequest *request, GHashTable *params, gpointer user_data)
{
	return handle(request, params, user_data, CHOOSE_BACK);
}

void
axis_music_web_tags_choose_register(
	AxisMusic *self,
	AxisWeb   *web
){
	axis_web_route_full(web, HTMX_METHOD_POST, "/music/tags/albums/:id/keep", AXIS_WEB_ROUTE_ADMIN, handle_keep, self);
	axis_web_route_full(web, HTMX_METHOD_POST, "/music/tags/albums/:id/let", AXIS_WEB_ROUTE_ADMIN, handle_let, self);
	axis_web_route_full(web, HTMX_METHOD_POST, "/music/tags/albums/:id/back", AXIS_WEB_ROUTE_ADMIN, handle_back, self);
	axis_web_route_full(web, HTMX_METHOD_POST, "/music/tags/albums/:id/skip", AXIS_WEB_ROUTE_ADMIN, handle_skip, self);
}
