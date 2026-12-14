/*
 * axis-movies-web-files.c - removing a movie, with or without its files
 * (delete-with-files)
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 *   GET  /films/:id/remove   the removal's page: remove the movie only (the
 *                            default), or with its files, each said in full;
 *                            writes nothing
 *   POST /films/:id/remove   confirm=yes; with files=yes also
 *                            files_confirm=yes and digest= (axis-movies-web.c
 *                            sends that post here)
 *
 * An administrator's (AXIS_WEB_ROUTE_ADMIN, the shell's CSRF check for the
 * post).  The review is made again for the post
 * (axis_movies_files_delete()): one that differs from the page's digest, or
 * that something is in the way of, changes nothing and shows the page again
 * with status 409.  The deletion itself is a job, followed on its page, the
 * movie being gone.  Every name is set as text.
 */

#include "modules/movies/axis-movies-web.h"

#include <string.h>

#include "core/axis-size.h"
#include "web/axis-web-attention.h"
#include "web/axis-web-auth-private.h"
#include "web/axis-web-browser-private.h"
#include "web/axis-web-storage-private.h"
#include "web/axis-web-text.h"
#include "web/axis-web-title-files.h"

#define ADD axis_web_storage_add

typedef struct
{
	gint64                 movie_id;
	gboolean               post;
	gchar                 *digest;
	gchar                 *user;
	AxisMovieFacts        *facts;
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
	axis_movie_facts_free(work->facts);
	axis_import_title_files_free(work->plan);
	g_clear_error(&work->error);
	g_free(work);
}

static void
files_run(
	AxisMovies *self,
	gpointer    data
){
	FilesWork *work = data;

	if (!axis_movies_get(self, work->movie_id, &work->facts, &work->error))
		return;
	if (work->post) {
		axis_movies_files_delete(self, work->movie_id, work->digest, work->user, &work->plan, &work->stale,
			&work->error);
		return;
	}
	if (axis_movies_files_review(self, work->movie_id, &work->plan, &work->error) ||
	    !g_error_matches(work->error, AXIS_MOVIES_ERROR, AXIS_MOVIES_ERROR_UNUSABLE))
		return;
	/* Without the import module the movie can still be removed alone. */
	g_clear_error(&work->error);
	work->plan = axis_import_title_files_new(AXIS_MOVIES_MODULE_ID, work->movie_id, -1);
	work->plan->busy = g_strdup("Axis cannot delete files now: its import module is not running.");
}

static HtmxResponse *
remove_page(
	HtmxRequest *request,
	FilesWork   *work,
	const gchar *notice,
	guint        status
){
	const AxisImportTitleFiles *plan = work->plan;
	g_autoptr(HtmxDiv) content = htmx_div_new();
	g_autofree gchar *label = axis_movies_title_label(work->facts->title, work->facts->year);
	g_autofree gchar *title = g_strdup_printf("Remove %s", label);
	g_autofree gchar *action = g_strdup_printf("/films/%" G_GINT64_FORMAT "/remove", work->movie_id);
	g_autofree gchar *back = g_strdup_printf("/title/%" G_GINT64_FORMAT, work->facts->title_id);
	gboolean can_delete = plan->busy == NULL && plan->take->len > 0;
	HtmxHeading *h1 = htmx_h1_new();
	HtmxResponse *response;
	HtmxNode *card;
	HtmxNode *form;
	HtmxDiv *actions;

	htmx_node_set_text_content(HTMX_NODE(h1), title);
	ADD(content, h1);
	ADD(content, axis_web_page_intro("Removing a movie makes Axis forget it: its searches, its blocklist and its "
		"monitoring. Its history is kept, and a download in progress is left with its client. Its files stay on disk "
		"unless you choose below to delete them too."));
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
		HtmxLabel *plain = htmx_label_new_for("film-remove-only");

		ADD(set, htmx_legend_new_with_text("Its files"));
		htmx_element_add_class(HTMX_ELEMENT(only), "field-check");
		htmx_input_set_name(radio, "files");
		htmx_input_set_value(radio, "no");
		htmx_element_set_id(HTMX_ELEMENT(radio), "film-remove-only");
		htmx_element_set_attribute(HTMX_ELEMENT(radio), "checked", "checked");
		htmx_node_set_text_content(HTMX_NODE(plain), work->facts->n_files > 0 ? "Remove the movie only. No file is "
			"touched: while its file is on disk and recognised by identification, it stays in Movies as In library, "
			"not managed." : "Remove the movie only. No file is touched.");
		ADD(only, radio);
		ADD(only, plain);
		ADD(set, only);
		if (can_delete) {
			HtmxDiv *with = htmx_div_new();
			HtmxInput *choice = htmx_input_new(HTMX_INPUT_RADIO);
			HtmxLabel *words = htmx_label_new_for("film-remove-files");
			g_autofree gchar *what = axis_web_title_files_what(plan);
			g_autofree gchar *line = g_strdup_printf("Also delete its %s", what);

			htmx_element_add_class(HTMX_ELEMENT(with), "field-check");
			htmx_input_set_name(choice, "files");
			htmx_input_set_value(choice, "yes");
			htmx_element_set_id(HTMX_ELEMENT(choice), "film-remove-files");
			htmx_node_set_text_content(HTMX_NODE(words), line);
			ADD(with, choice);
			ADD(with, words);
			ADD(set, with);
			ADD(set, axis_web_title_files_review(plan));
			{
				g_autofree gchar *count = axis_web_count(plan->take->len, "file", "files");
				g_autofree gchar *tick = g_strdup_printf("Yes, delete these %s too", count);

				ADD(set, axis_web_storage_checkbox("film-remove-files-confirm", tick, "files_confirm", FALSE));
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
	ADD(form, axis_web_storage_checkbox("film-remove-confirm", "Yes, remove this movie", "confirm", TRUE));
	actions = htmx_div_new();
	htmx_element_add_class(HTMX_ELEMENT(actions), "actions");
	ADD(actions, axis_web_auth_button("Remove", "button-danger"));
	ADD(actions, axis_web_browser_link(back, "Keep it"));
	ADD(form, actions);
	ADD(card, form);
	ADD(content, card);
	response = axis_web_page_respond(request, title, HTMX_NODE(content));
	if (status != 200)
		htmx_response_set_status(response, status);
	return response;
}

static HtmxResponse *
files_done(
	AxisMovies  *self,
	HtmxRequest *request,
	gpointer     data
){
	FilesWork *work = data;

	if (work->error != NULL) {
		g_autofree gchar *message = NULL;

		if (work->error->domain != AXIS_MOVIES_ERROR)
			return axis_web_internal_error(request, work->error);
		if (work->error->code == AXIS_MOVIES_ERROR_NOT_FOUND)
			return axis_web_error_respond(request, 404, "Not found", "There is no such movie.");
		message = g_strdup_printf("%c%s.", g_ascii_toupper(work->error->message[0]), work->error->message + 1);
		return axis_web_error_respond(request, 409, "Not removed", message);
	}
	if (!work->post)
		return remove_page(request, work, NULL, 200);
	if (work->stale || work->plan->busy != NULL) {
		axis_web_storage_audit(request, "movie %" G_GINT64_FORMAT ": not removed with its files: %s", work->movie_id,
			work->stale ? "the page was out of date" : work->plan->busy);
		return remove_page(request, work, work->stale ? "Nothing was removed or deleted: what would be deleted "
			"changed since the page was shown (a file came or went, or its link changed). This is how it stands now: "
			"look again, then confirm." : NULL, 409);
	}
	{
		g_autofree gchar *size = axis_size_format(work->plan->bytes);

		axis_web_storage_audit(request, "movie %" G_GINT64_FORMAT " removed with its files: %u files (%s) into the "
			"recycle folder, job %" G_GINT64_FORMAT, work->movie_id, work->plan->take->len, size, work->plan->job_id);
	}
	/* What needs attention follows a person's change at once: a title gone,
	 * or a season not monitored. */
	axis_web_attention_titles_changed(axis_web_from_request(request), AXIS_MOVIES_MODULE_ID);
	if (work->plan->job_id > 0) {
		g_autofree gchar *location = g_strdup_printf("/jobs/%" G_GINT64_FORMAT, work->plan->job_id);

		return axis_web_auth_redirect(request, location);
	}
	return axis_web_auth_redirect(request, "/films?done=removed");
}

/* POST /films/:id/remove with files=yes (from handle_remove in
 * axis-movies-web.c). */
HtmxResponse *
axis_movies_web_files_remove(
	HtmxRequest *request,
	GHashTable  *params,
	gpointer     user_data
){
	gint64 id = axis_web_storage_param_id(params);
	const gchar *digest = htmx_request_get_form_value(request, "digest");
	FilesWork *work;

	if (id <= 0)
		return axis_web_error_respond(request, 404, "Not found", "There is no such movie.");
	if (!axis_web_storage_form_yes(request, "confirm"))
		return axis_web_error_respond(request, 400, "Not removed", "Tick the box to confirm.");
	if (!axis_web_storage_form_yes(request, "files_confirm"))
		return axis_web_error_respond(request, 400, "Not removed", "Tick the box to delete its files too, or choose to "
			"remove the movie only. Nothing was removed.");
	if (!axis_web_title_files_digest_valid(digest))
		return axis_web_error_respond(request, 400, "Not removed", "The form is not complete: open the page again.");
	work = g_new0(FilesWork, 1);
	work->movie_id = id;
	work->post = TRUE;
	work->digest = g_strdup(digest);
	work->user = g_strdup(axis_web_request_get_username(request));
	return axis_movies_web_dispatch(user_data, request, files_run, files_done, work, files_work_free);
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
		return axis_web_error_respond(request, 404, "Not found", "There is no such movie.");
	work = g_new0(FilesWork, 1);
	work->movie_id = id;
	return axis_movies_web_dispatch(user_data, request, files_run, files_done, work, files_work_free);
}

void
axis_movies_web_register_files(
	AxisMovies *self,
	AxisWeb    *web
){
	axis_web_route_full(web, HTMX_METHOD_GET, "/films/:id/remove", AXIS_WEB_ROUTE_ADMIN, handle_remove_page, self);
}
