/*
 * axis-tv-web-files.c - removing a series, with or without its files, and
 * deleting the files of one season (delete-with-files)
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 *   GET  /series/:id/remove                   the removal's page: remove the
 *                                             series only (the default), or
 *                                             with its files, each said in
 *                                             full; writes nothing
 *   POST /series/:id/remove                   confirm=yes; with files=yes
 *                                             also files_confirm=yes and
 *                                             digest= (axis-tv-web.c sends
 *                                             that post here)
 *   GET  /series/:id/season/:number/delete    the deletion of a season's
 *                                             files: what goes, what stays;
 *                                             writes nothing
 *   POST /series/:id/season/:number/delete    confirm=yes, digest=, stop=yes
 *                                             (stop monitoring the season)
 *
 * All an administrator's (AXIS_WEB_ROUTE_ADMIN, the shell's CSRF check for
 * the posts).  The review is made again for a post (axis_tv_files_delete()):
 * one that differs from the page's digest, or that something is in the way
 * of, changes nothing and shows the page again with status 409.  The
 * deletion itself is a job: a season's post comes back to the series' page,
 * which says how far it is; a removal goes to the job's page, the series
 * being gone.  Every name is set as text.
 */

#include "modules/tv/axis-tv-web.h"

#include <string.h>

#include "web/axis-web-attention.h"
#include "web/axis-web-auth-private.h"
#include "web/axis-web-browser-private.h"
#include "web/axis-web-place.h"
#include "web/axis-web-storage-private.h"
#include "web/axis-web-text.h"
#include "web/axis-web-title-files.h"

#define ADD axis_web_storage_add

typedef struct
{
	gint64                 series_id;
	gint                   season;	/* -1: the whole series, removed */
	gboolean               post;
	gchar                 *digest;
	gboolean               stop;
	gchar                 *user;
	AxisTvSeries          *series;
	AxisImportTitleFiles  *plan;
	gboolean               stale;
	GError                *error;
} FilesWork;

static void
files_work_free(gpointer data)
{
	FilesWork *work = data;

	g_free(work->digest);
	g_free(work->user);
	axis_tv_series_free(work->series);
	axis_import_title_files_free(work->plan);
	g_clear_error(&work->error);
	g_free(work);
}

static void
files_run(
	AxisTv   *self,
	gpointer  data
){
	FilesWork *work = data;

	if (!axis_tv_get(self, work->series_id, &work->series, NULL, &work->error))
		return;
	if (work->post) {
		axis_tv_files_delete(self, work->series_id, work->season, work->digest, work->stop, work->user, &work->plan,
			&work->stale, &work->error);
		return;
	}
	if (axis_tv_files_review(self, work->series_id, work->season, &work->plan, &work->error) || work->season >= 0 ||
	    !g_error_matches(work->error, AXIS_TV_ERROR, AXIS_TV_ERROR_UNUSABLE))
		return;
	/* Without the import module the series can still be removed alone. */
	g_clear_error(&work->error);
	work->plan = axis_import_title_files_new(AXIS_TV_MODULE_ID, work->series_id, -1);
	work->plan->busy = g_strdup("Axis cannot delete files now: its import module is not running.");
}

/* "season 2", "the specials". */
static gchar *
season_words(gint season)
{
	return season == 0 ? g_strdup("the specials") : g_strdup_printf("season %d", season);
}

static HtmxResponse *
respond(
	HtmxRequest *request,
	const gchar *title,
	HtmxDiv     *content,
	guint        status
){
	HtmxResponse *response = axis_web_page_respond(request, title, HTMX_NODE(content));

	if (status != 200)
		htmx_response_set_status(response, status);
	return response;
}

/* GET /series/:id/remove, and its post again when it changed nothing. */
static HtmxResponse *
remove_page(
	HtmxRequest *request,
	FilesWork   *work,
	const gchar *notice,
	guint        status
){
	const AxisImportTitleFiles *plan = work->plan;
	g_autoptr(HtmxDiv) content = htmx_div_new();
	g_autofree gchar *label = axis_tv_series_label(work->series->title, work->series->year);
	g_autofree gchar *title = g_strdup_printf("Remove %s", label);
	g_autofree gchar *action = g_strdup_printf("/series/%" G_GINT64_FORMAT "/remove", work->series_id);
	g_autofree gchar *back = g_strdup_printf("/series/%" G_GINT64_FORMAT, work->series_id);
	gboolean can_delete = plan->busy == NULL && plan->take->len > 0;
	HtmxHeading *h1 = htmx_h1_new();
	HtmxNode *card;
	HtmxNode *form;
	HtmxDiv *actions;

	htmx_node_set_text_content(HTMX_NODE(h1), title);
	ADD(content, h1);
	ADD(content, axis_web_page_intro("Removing a series makes Axis forget it: its searches, its blocklist and its "
		"monitoring. Its history is kept, and any download in progress is left with its client. Its files stay on "
		"disk unless you choose below to delete them too."));
	if (notice != NULL)
		ADD(content, axis_web_auth_notice(TRUE, notice));
	card = axis_web_storage_card("What to remove");
	form = axis_web_auth_post_form(request, action);
	htmx_element_add_class(HTMX_ELEMENT(form), "form");
	htmx_element_add_class(HTMX_ELEMENT(form), "title-remove-form");
	{
		HtmxFieldset *set = htmx_fieldset_new();
		HtmxDiv *only = htmx_div_new();
		HtmxInput *radio = htmx_input_new(HTMX_INPUT_RADIO);
		HtmxLabel *plain = htmx_label_new_for("series-remove-only");

		ADD(set, htmx_legend_new_with_text("Its files"));
		htmx_element_add_class(HTMX_ELEMENT(only), "field-check");
		htmx_input_set_name(radio, "files");
		htmx_input_set_value(radio, "no");
		htmx_element_set_id(HTMX_ELEMENT(radio), "series-remove-only");
		htmx_element_set_attribute(HTMX_ELEMENT(radio), "checked", "checked");
		htmx_node_set_text_content(HTMX_NODE(plain), "Remove the series only. No file is touched: while its episodes "
			"are on disk and recognised by Identify, it stays in TV as a series on disk that Axis does not manage.");
		ADD(only, radio);
		ADD(only, plain);
		ADD(set, only);
		if (can_delete) {
			HtmxDiv *with = htmx_div_new();
			HtmxInput *choice = htmx_input_new(HTMX_INPUT_RADIO);
			HtmxLabel *words = htmx_label_new_for("series-remove-files");
			g_autofree gchar *what = axis_web_title_files_what(plan);
			g_autofree gchar *line = g_strdup_printf("Also delete its %s", what);

			htmx_element_add_class(HTMX_ELEMENT(with), "field-check");
			htmx_input_set_name(choice, "files");
			htmx_input_set_value(choice, "yes");
			htmx_element_set_id(HTMX_ELEMENT(choice), "series-remove-files");
			htmx_node_set_text_content(HTMX_NODE(words), line);
			ADD(with, choice);
			ADD(with, words);
			ADD(set, with);
			ADD(set, axis_web_title_files_review(plan));
			{
				g_autofree gchar *count = axis_web_count(plan->take->len, "file", "files");
				g_autofree gchar *tick = g_strdup_printf("Yes, delete these %s too", count);

				ADD(set, axis_web_storage_checkbox("series-remove-files-confirm", tick, "files_confirm", FALSE));
			}
			ADD(set, axis_web_storage_text("help", "Deleting needs both: the choice above and this tick."));
			ADD(form, axis_web_auth_hidden("digest", plan->digest));
		} else if (plan->busy != NULL) {
			g_autofree gchar *text = g_strdup_printf("Its files cannot be deleted now: %s", plan->busy);

			ADD(set, axis_web_storage_text("notice notice-warning", text));
			{
				HtmxNode *link = axis_web_title_files_busy_link(plan);

				if (link != NULL)
					ADD(set, link);
			}
		} else {
			ADD(set, axis_web_storage_text("help", "It has no file Axis could delete."));
			if (plan->left->len > 0)
				ADD(set, axis_web_title_files_review(plan));
		}
		ADD(form, set);
	}
	ADD(form, axis_web_storage_checkbox("series-remove-confirm", "Yes, remove this series", "confirm", TRUE));
	actions = htmx_div_new();
	htmx_element_add_class(HTMX_ELEMENT(actions), "actions");
	ADD(actions, axis_web_auth_button("Remove", "button-danger"));
	ADD(actions, axis_web_browser_link(back, "Keep it"));
	ADD(form, actions);
	ADD(card, form);
	ADD(content, card);
	return respond(request, title, content, status);
}

/* GET /series/:id/season/:number/delete, and its post again. */
static HtmxResponse *
season_page(
	HtmxRequest *request,
	FilesWork   *work,
	const gchar *notice,
	guint        status
){
	const AxisImportTitleFiles *plan = work->plan;
	g_autoptr(HtmxDiv) content = htmx_div_new();
	g_autofree gchar *label = axis_tv_series_label(work->series->title, work->series->year);
	g_autofree gchar *which = season_words(work->season);
	g_autofree gchar *title = g_strdup_printf("Delete the files of %s of %s", which, label);
	g_autofree gchar *action = g_strdup_printf("/series/%" G_GINT64_FORMAT "/season/%d/delete", work->series_id,
		work->season);
	g_autofree gchar *back = g_strdup_printf("/series/%" G_GINT64_FORMAT "?season=%d#season-%d", work->series_id,
		work->season, work->season);
	HtmxHeading *h1 = htmx_h1_new();
	HtmxNode *card;
	HtmxNode *form;
	HtmxDiv *actions;

	htmx_node_set_text_content(HTMX_NODE(h1), title);
	ADD(content, h1);
	{
		g_autofree gchar *intro = g_strdup_printf("The series stays, with its other seasons, its profile and its "
			"history. Only the files of %s go, and nothing changes until you confirm below.", which);

		ADD(content, axis_web_page_intro(intro));
	}
	if (notice != NULL)
		ADD(content, axis_web_auth_notice(TRUE, notice));
	card = axis_web_storage_card("What is deleted");
	ADD(content, card);
	if (plan->busy != NULL) {
		ADD(card, axis_web_auth_notice(TRUE, plan->busy));
		{
			HtmxNode *link = axis_web_title_files_busy_link(plan);

			if (link != NULL)
				ADD(card, link);
		}
		ADD(card, axis_web_storage_text("help", "Nothing can be deleted now."));
		ADD(content, axis_web_browser_link(back, "Back to the series"));
		return respond(request, title, content, status);
	}
	if (plan->take->len == 0) {
		g_autofree gchar *text = g_strdup_printf("%c%s has no file Axis could delete.", g_ascii_toupper(which[0]),
			which + 1);

		ADD(card, axis_web_storage_text(NULL, text));
		if (plan->left->len > 0)
			ADD(card, axis_web_title_files_review(plan));
		ADD(content, axis_web_browser_link(back, "Back to the series"));
		return respond(request, title, content, status);
	}
	{
		g_autofree gchar *what = axis_web_title_files_what(plan);
		g_autofree gchar *text = g_strdup_printf("Its %s.", what);

		ADD(card, axis_web_storage_text(NULL, text));
	}
	ADD(card, axis_web_title_files_review(plan));
	form = axis_web_auth_post_form(request, action);
	htmx_element_add_class(HTMX_ELEMENT(form), "form");
	htmx_element_add_class(HTMX_ELEMENT(form), "season-delete-form");
	ADD(form, axis_web_auth_hidden("digest", plan->digest));
	ADD(form, axis_web_storage_checkbox_full("season-delete-stop", "Stop monitoring this season", "stop", FALSE,
		TRUE));
	ADD(form, axis_web_storage_text("help", "Otherwise Axis sees its episodes as missing once their files are gone, "
		"and downloads them again."));
	{
		g_autofree gchar *count = axis_web_count(plan->take->len, "file", "files");
		g_autofree gchar *tick = g_strdup_printf("Yes, delete these %s", count);

		ADD(form, axis_web_storage_checkbox("season-delete-confirm", tick, "confirm", TRUE));
	}
	actions = htmx_div_new();
	htmx_element_add_class(HTMX_ELEMENT(actions), "actions");
	ADD(actions, axis_web_auth_button("Delete the files", "button-danger"));
	ADD(actions, axis_web_browser_link(back, "Keep them"));
	ADD(form, actions);
	ADD(card, form);
	return respond(request, title, content, status);
}

static HtmxResponse *
files_done(
	AxisTv      *self,
	HtmxRequest *request,
	gpointer     data
){
	FilesWork *work = data;
	const gchar *what;

	if (work->error != NULL) {
		g_autofree gchar *message = NULL;

		if (work->error->domain != AXIS_TV_ERROR)
			return axis_web_internal_error(request, work->error);
		if (work->error->code == AXIS_TV_ERROR_NOT_FOUND)
			return axis_web_error_respond(request, 404, "Not found", work->season >= 0 ? "There is no such season." :
				"There is no such series.");
		message = g_strdup_printf("%c%s.", g_ascii_toupper(work->error->message[0]), work->error->message + 1);
		return axis_web_error_respond(request, work->error->code == AXIS_TV_ERROR_INVALID ? 400 : 409,
			work->season >= 0 ? "Not deleted" : "Not removed", message);
	}
	if (!work->post)
		return work->season >= 0 ? season_page(request, work, NULL, 200) : remove_page(request, work, NULL, 200);
	what = work->season >= 0 ? "files of a season" : "series with its files";
	if (work->stale || work->plan->busy != NULL) {
		const gchar *why = work->stale ? "Nothing was deleted: what would be deleted changed since the page was shown "
			"(a file came or went, or its link changed). This is how it stands now: look again, then confirm." :
			work->plan->busy;

		axis_web_storage_audit(request, "series %" G_GINT64_FORMAT ": %s not deleted: %s", work->series_id, what,
			work->stale ? "the page was out of date" : work->plan->busy);
		return work->season >= 0 ? season_page(request, work, why, 409) :
			remove_page(request, work, work->stale ? why : NULL, 409);
	}
	{
		g_autofree gchar *size = axis_size_format(work->plan->bytes);

		axis_web_storage_audit(request, "series %" G_GINT64_FORMAT " %s: %u files (%s) into the recycle folder, job %"
			G_GINT64_FORMAT "%s", work->series_id, work->season >= 0 ? "season files deleted" : "removed with its files",
			work->plan->take->len, size, work->plan->job_id, work->season >= 0 && work->stop ?
			", season not monitored" : "");
	}
	/* What needs attention follows a person's change at once: a title gone,
	 * or a season not monitored. */
	axis_web_attention_titles_changed(axis_web_from_request(request), AXIS_TV_MODULE_ID);
	if (work->season >= 0) {
		g_autofree gchar *page = g_strdup_printf("/series/%" G_GINT64_FORMAT "?season=%d", work->series_id,
			work->season);
		g_autofree gchar *place = g_strdup_printf("season-%d", work->season);

		return axis_web_place_redirect(request, page, work->stop ? "files_deleting_stopped" : "files_deleting",
			place);
	}
	/* The series is gone: its files' deletion is followed on the job's page;
	 * one that had none to take is a plain removal. */
	if (work->plan->job_id > 0) {
		g_autofree gchar *location = g_strdup_printf("/jobs/%" G_GINT64_FORMAT, work->plan->job_id);

		return axis_web_auth_redirect(request, location);
	}
	return axis_web_auth_redirect(request, "/series?done=removed");
}

/* POST /series/:id/remove with files=yes (from handle_remove in
 * axis-tv-web.c). */
HtmxResponse *
axis_tv_web_files_remove(
	HtmxRequest *request,
	GHashTable  *params,
	gpointer     user_data
){
	gint64 id = axis_web_storage_param_id(params);
	const gchar *digest = htmx_request_get_form_value(request, "digest");
	FilesWork *work;

	if (id <= 0)
		return axis_web_error_respond(request, 404, "Not found", "There is no such series.");
	if (!axis_web_storage_form_yes(request, "confirm"))
		return axis_web_error_respond(request, 400, "Not removed", "Tick the box to confirm.");
	if (!axis_web_storage_form_yes(request, "files_confirm"))
		return axis_web_error_respond(request, 400, "Not removed", "Tick the box to delete its files too, or choose to "
			"remove the series only. Nothing was removed.");
	if (!axis_web_title_files_digest_valid(digest))
		return axis_web_error_respond(request, 400, "Not removed", "The form is not complete: open the page again.");
	work = g_new0(FilesWork, 1);
	work->series_id = id;
	work->season = -1;
	work->post = TRUE;
	work->digest = g_strdup(digest);
	work->user = g_strdup(axis_web_request_get_username(request));
	return axis_tv_web_dispatch(user_data, request, files_run, files_done, work, files_work_free);
}

static HtmxResponse *
handle_remove_page(
	HtmxRequest *request,
	GHashTable  *params,
	gpointer     user_data
){
	gint64 id = axis_web_storage_param_id(params);
	FilesWork *work;

	if (id <= 0)
		return axis_web_error_respond(request, 404, "Not found", "There is no such series.");
	work = g_new0(FilesWork, 1);
	work->series_id = id;
	work->season = -1;
	return axis_tv_web_dispatch(user_data, request, files_run, files_done, work, files_work_free);
}

static gint
param_season(GHashTable *params)
{
	const gchar *number = params != NULL ? g_hash_table_lookup(params, "number") : NULL;
	guint64 value = 0;

	if (number == NULL || !g_ascii_string_to_unsigned(number, 10, 0, 10000, &value, NULL))
		return -1;
	return (gint)value;
}

static HtmxResponse *
handle_season_page(
	HtmxRequest *request,
	GHashTable  *params,
	gpointer     user_data
){
	gint64 id = axis_web_storage_param_id(params);
	gint season = param_season(params);
	FilesWork *work;

	if (id <= 0 || season < 0)
		return axis_web_error_respond(request, 404, "Not found", "There is no such season.");
	work = g_new0(FilesWork, 1);
	work->series_id = id;
	work->season = season;
	return axis_tv_web_dispatch(user_data, request, files_run, files_done, work, files_work_free);
}

static HtmxResponse *
handle_season_delete(
	HtmxRequest *request,
	GHashTable  *params,
	gpointer     user_data
){
	gint64 id = axis_web_storage_param_id(params);
	gint season = param_season(params);
	const gchar *digest = htmx_request_get_form_value(request, "digest");
	FilesWork *work;

	if (id <= 0 || season < 0)
		return axis_web_error_respond(request, 404, "Not found", "There is no such season.");
	if (!axis_web_storage_form_yes(request, "confirm"))
		return axis_web_error_respond(request, 400, "Not deleted", "Tick the box to confirm.");
	if (!axis_web_title_files_digest_valid(digest))
		return axis_web_error_respond(request, 400, "Not deleted", "The form is not complete: open the page again.");
	work = g_new0(FilesWork, 1);
	work->series_id = id;
	work->season = season;
	work->post = TRUE;
	work->digest = g_strdup(digest);
	work->stop = axis_web_storage_form_yes(request, "stop");
	work->user = g_strdup(axis_web_request_get_username(request));
	return axis_tv_web_dispatch(user_data, request, files_run, files_done, work, files_work_free);
}

void
axis_tv_web_register_files(
	AxisTv  *self,
	AxisWeb *web
){
	axis_web_route_full(web, HTMX_METHOD_GET, "/series/:id/remove", AXIS_WEB_ROUTE_ADMIN, handle_remove_page, self);
	axis_web_route_full(web, HTMX_METHOD_GET, "/series/:id/season/:number/delete", AXIS_WEB_ROUTE_ADMIN,
		handle_season_page, self);
	axis_web_route_full(web, HTMX_METHOD_POST, "/series/:id/season/:number/delete", AXIS_WEB_ROUTE_ADMIN,
		handle_season_delete, self);
}
