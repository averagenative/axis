/*
 * axis-tv-web-files.c - removing a series, with or without its files, and
 * deleting the files of one season (delete-with-files)
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 *   GET  /series/:id/remove                   the removal's page: what its
 *                                             files are, and two buttons,
 *                                             "Remove, and keep its files"
 *                                             and "Remove, and delete its N
 *                                             files"; writes nothing
 *   POST /series/:id/remove                   confirm=yes and keep_files=yes,
 *                                             or delete_files=yes with
 *                                             digest= (axis-tv-web.c sends
 *                                             that post here); anything else
 *                                             is refused with 400
 *   GET  /series/:id/season/:number/delete    the deletion of a season's
 *                                             files: what goes, what stays;
 *                                             writes nothing
 *   POST /series/:id/season/:number/delete    confirm=yes, digest=, stop=yes
 *                                             (stop monitoring the season)
 *   GET  /series/on-disk/:id/delete           the deletion of the files of a
 *                                             series on disk that Axis does
 *                                             not manage (by its title): the
 *                                             files Identify ties to it;
 *                                             writes nothing
 *   POST /series/on-disk/:id/delete           confirm=yes, digest=; the job's
 *                                             page is next
 *
 * All an administrator's (AXIS_WEB_ROUTE_ADMIN, the shell's CSRF check for
 * the posts).  The review is made again for a post (axis_tv_files_delete()):
 * one that differs from the page's digest, or that something is in the way
 * of, changes nothing and shows the page again with status 409.  The
 * deletion itself is a job: a season's post comes back to the series' page,
 * which says how far it is; a removal goes to the list of series, which says
 * the series was removed and its files are being deleted, with a link to the
 * job.  Every name is set as text.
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
#include "web/axis-web-action-row.h"

#define ADD axis_web_storage_add

typedef struct
{
	gint64                 series_id;
	gint                   season;	/* -1: the whole series, removed */
	gint64                 title_id;	/* else: a series on disk Axis does not manage, its files */
	gboolean               post;
	gchar                 *digest;
	gboolean               stop;
	gchar                 *user;
	AxisTvSeries          *series;
	AxisImportTitleFiles  *plan;
	gboolean               stale;
	guint                  no_episode;	/* a season's page: the series' files on no episode */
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

	/* A series on disk: by its title, nothing of Axis's own to read. */
	if (work->title_id > 0) {
		if (work->post)
			axis_tv_disk_files_delete(self, work->title_id, work->digest, work->user, &work->plan, &work->stale,
				&work->error);
		else
			axis_tv_disk_files_review(self, work->title_id, &work->plan, &work->error);
		return;
	}
	if (!axis_tv_get(self, work->series_id, &work->series, NULL, &work->error))
		return;
	if (work->post) {
		axis_tv_files_delete(self, work->series_id, work->season, work->digest, work->stop, work->user, &work->plan,
			&work->stale, &work->error);
		if (work->season >= 0 && work->error == NULL && (work->stale || work->plan->busy != NULL))
			axis_tv_files_no_episode(self, work->series_id, &work->no_episode, NULL);
		return;
	}
	if (axis_tv_files_review(self, work->series_id, work->season, &work->plan, &work->error)) {
		/* A season's deletion leaves the series' files on no episode: its page
		 * says how many, and where they go. */
		if (work->season >= 0)
			axis_tv_files_no_episode(self, work->series_id, &work->no_episode, NULL);
		return;
	}
	if (work->season >= 0 || !g_error_matches(work->error, AXIS_TV_ERROR, AXIS_TV_ERROR_UNUSABLE))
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

	htmx_node_set_text_content(HTMX_NODE(h1), title);
	ADD(content, h1);
	ADD(content, axis_web_page_intro("Removing a series makes Axis forget it: its searches, its blocklist and its "
		"monitoring. Its history is kept, and any download in progress is left with its client. The button you press "
		"below says what becomes of its files: kept on disk, or deleted too."));
	if (notice != NULL)
		ADD(content, axis_web_auth_notice(TRUE, notice));
	/* What is deleted with the second button, first; then the confirmation;
	 * then what stays. */
	if (can_delete) {
		g_autofree gchar *count = axis_web_count(plan->take->len, "file", "files");
		g_autofree gchar *note = g_strdup_printf("These go only with the button \"Remove, and delete its %s\".",
			count);

		ADD(content, axis_web_title_files_deleted_card(plan, note));
	}
	card = axis_web_storage_card("Remove this series");
	htmx_element_add_class(HTMX_ELEMENT(card), "title-files-confirm");
	if (plan->busy != NULL) {
		g_autofree gchar *text = g_strdup_printf("Its files cannot be deleted now: %s", plan->busy);

		ADD(card, axis_web_storage_text("notice notice-warning", text));
		{
			HtmxNode *link = axis_web_title_files_busy_link(plan);

			if (link != NULL)
				ADD(card, link);
		}
	} else if (!can_delete)
		ADD(card, axis_web_storage_text("help", "It has no file Axis could delete."));
	form = axis_web_auth_post_form(request, action);
	htmx_element_add_class(HTMX_ELEMENT(form), "form");
	htmx_element_add_class(HTMX_ELEMENT(form), "title-remove-form");
	axis_web_title_files_remove_buttons(form, plan, "series", "series", "While Identify recognises its episodes on "
		"disk, it stays in TV as a series on disk that Axis does not manage.", back);
	ADD(card, form);
	ADD(content, card);
	if (can_delete || (plan->busy == NULL && plan->left->len > 0))
		ADD(content, axis_web_title_files_stays_card(plan, NULL));
	return respond(request, title, content, status);
}

/* Words beside a link. */
static HtmxNode *
text_span(const gchar *text)
{
	HtmxSpan *span = htmx_span_new();

	htmx_node_set_text_content(HTMX_NODE(span), text);
	return HTMX_NODE(span);
}

/* A season's page: the series' files on no episode, which a season's
 * deletion leaves, and where they can be deleted. */
static HtmxNode *
no_episode_note(const FilesWork *work)
{
	HtmxP *line = htmx_p_new();
	g_autofree gchar *remove = g_strdup_printf("/series/%" G_GINT64_FORMAT "/remove", work->series_id);
	g_autofree gchar *series = g_strdup_printf("/series/%" G_GINT64_FORMAT, work->series_id);
	g_autofree gchar *count = axis_web_count(work->no_episode, "file", "files");
	g_autofree gchar *text = g_strdup_printf("The series also has %s on no episode, which %s to no season: %s here. "
		"%s when you remove the series with its files (", count, work->no_episode == 1 ? "belongs" : "belong",
		work->no_episode == 1 ? "it stays" : "they stay", work->no_episode == 1 ? "It goes" : "They go");

	htmx_element_add_class(HTMX_ELEMENT(line), "help");
	htmx_element_add_class(HTMX_ELEMENT(line), "title-files-no-episode");
	ADD(line, text_span(text));
	ADD(line, axis_web_browser_link(remove, "Remove"));
	ADD(line, text_span("), or one at a time from each file's own page (Delete this file): the "));
	ADD(line, axis_web_browser_link(series, "series' page"));
	ADD(line, text_span(" lists them under Files on disk on no episode, each name a link to its page."));
	return HTMX_NODE(line);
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
	AxisWebActionRow *actions;

	htmx_node_set_text_content(HTMX_NODE(h1), title);
	ADD(content, h1);
	{
		g_autofree gchar *intro = g_strdup_printf("The series stays, with its other seasons, its profile and its "
			"history. Only the files of %s go, and nothing changes until you confirm below.", which);

		ADD(content, axis_web_page_intro(intro));
	}
	if (notice != NULL)
		ADD(content, axis_web_auth_notice(TRUE, notice));
	if (plan->busy != NULL) {
		card = axis_web_storage_card("Delete these files");
		ADD(content, card);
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

		card = axis_web_storage_card("Delete these files");
		ADD(content, card);
		ADD(card, axis_web_storage_text(NULL, text));
		if (plan->left->len > 0)
			ADD(content, axis_web_title_files_stays_card(plan, NULL));
		ADD(content, axis_web_browser_link(back, "Back to the series"));
		return respond(request, title, content, status);
	}
	/* What is deleted, then the confirmation, then what stays. */
	ADD(content, axis_web_title_files_deleted_card(plan, NULL));
	card = axis_web_storage_card("Delete these files");
	htmx_element_add_class(HTMX_ELEMENT(card), "title-files-confirm");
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
	/* The way back first, the deletion last and apart. */
	actions = axis_web_action_row_new(NULL);
	axis_web_action_row_link(actions, AXIS_WEB_ACTION_PLAIN, back, "Keep them");
	axis_web_action_row_add(actions, AXIS_WEB_ACTION_DANGER, axis_web_auth_button("Delete the files", "button-danger"));
	ADD(form, axis_web_action_row_end(actions));
	ADD(card, form);
	ADD(content, card);
	{
		HtmxDiv *more = htmx_div_new();
		g_autofree gchar *others = g_strdup_printf("The files of its other seasons, and the series itself, stay: only "
			"the files of %s go.", which);

		ADD(more, axis_web_storage_text("help", others));
		if (work->no_episode > 0)
			ADD(more, no_episode_note(work));
		ADD(content, axis_web_title_files_stays_card(plan, HTMX_NODE(more)));
	}
	return respond(request, title, content, status);
}

/* GET /series/on-disk/:id/delete, and its post again: the files of a series
 * on disk that Axis does not manage. */
static HtmxResponse *
disk_page(
	HtmxRequest *request,
	FilesWork   *work,
	const gchar *notice,
	guint        status
){
	const AxisImportTitleFiles *plan = work->plan;
	g_autoptr(HtmxDiv) content = htmx_div_new();
	g_autofree gchar *title = g_strdup_printf("Delete the files of %s", plan->title_label);
	g_autofree gchar *action = g_strdup_printf("/series/on-disk/%" G_GINT64_FORMAT "/delete", work->title_id);
	g_autofree gchar *back = g_strdup_printf("/series/on-disk/%" G_GINT64_FORMAT, work->title_id);
	HtmxHeading *h1 = htmx_h1_new();
	HtmxNode *card;
	HtmxNode *form;
	AxisWebActionRow *actions;

	htmx_node_set_text_content(HTMX_NODE(h1), title);
	ADD(content, h1);
	ADD(content, axis_web_page_intro("Axis does not manage this series: nothing of it is in Axis to remove, and "
		"nothing is searched for. Only the files that Identify ties to it go, and nothing changes until you confirm "
		"below."));
	if (notice != NULL)
		ADD(content, axis_web_auth_notice(TRUE, notice));
	if (plan->busy != NULL || plan->take->len == 0) {
		card = axis_web_storage_card("Delete these files");
		ADD(content, card);
		if (plan->busy != NULL) {
			HtmxNode *link = axis_web_title_files_busy_link(plan);

			ADD(card, axis_web_auth_notice(TRUE, plan->busy));
			if (link != NULL)
				ADD(card, link);
			ADD(card, axis_web_storage_text("help", "Nothing can be deleted now."));
		} else
			ADD(card, axis_web_storage_text(NULL, "It has no file Axis could delete."));
		if (plan->busy == NULL && plan->left->len > 0)
			ADD(content, axis_web_title_files_stays_card(plan, NULL));
		ADD(content, axis_web_browser_link(back, "Back to the series"));
		return respond(request, title, content, status);
	}
	ADD(content, axis_web_title_files_deleted_card(plan, NULL));
	card = axis_web_storage_card("Delete these files");
	htmx_element_add_class(HTMX_ELEMENT(card), "title-files-confirm");
	form = axis_web_auth_post_form(request, action);
	htmx_element_add_class(HTMX_ELEMENT(form), "form");
	htmx_element_add_class(HTMX_ELEMENT(form), "disk-delete-form");
	ADD(form, axis_web_auth_hidden("digest", plan->digest));
	{
		g_autofree gchar *count = axis_web_count(plan->take->len, "file", "files");
		g_autofree gchar *tick = g_strdup_printf("Yes, delete these %s", count);

		ADD(form, axis_web_storage_checkbox("disk-delete-confirm", tick, "confirm", TRUE));
	}
	/* The way back first, the deletion last and apart. */
	actions = axis_web_action_row_new(NULL);
	axis_web_action_row_link(actions, AXIS_WEB_ACTION_PLAIN, back, "Keep them");
	axis_web_action_row_add(actions, AXIS_WEB_ACTION_DANGER, axis_web_auth_button("Delete the files", "button-danger"));
	ADD(form, axis_web_action_row_end(actions));
	ADD(card, form);
	ADD(content, card);
	ADD(content, axis_web_title_files_stays_card(plan, NULL));
	return respond(request, title, content, status);
}

/* A series on disk's page, or its post, done. */
static HtmxResponse *
disk_done(
	HtmxRequest *request,
	FilesWork   *work
){
	if (work->error != NULL) {
		g_autofree gchar *message = NULL;

		if (work->error->domain != AXIS_TV_ERROR)
			return axis_web_internal_error(request, work->error);
		if (work->error->code == AXIS_TV_ERROR_NOT_FOUND)
			return axis_web_error_respond(request, 404, "Not found", "There is no such series on disk.");
		message = g_strdup_printf("%c%s.", g_ascii_toupper(work->error->message[0]), work->error->message + 1);
		return axis_web_error_respond(request, work->error->code == AXIS_TV_ERROR_INVALID ? 400 : 409, "Not deleted",
			message);
	}
	if (!work->post)
		return disk_page(request, work, NULL, 200);
	if (work->stale || work->plan->busy != NULL) {
		axis_web_storage_audit(request, "series on disk %" G_GINT64_FORMAT ": files not deleted: %s", work->title_id,
			work->stale ? "the page was out of date" : work->plan->busy);
		return disk_page(request, work, work->stale ? "Nothing was deleted: what would be deleted changed since the "
			"page was shown (a file came or went, or its link changed). This is how it stands now: look again, then "
			"confirm." : NULL, 409);
	}
	{
		g_autofree gchar *size = axis_size_format(work->plan->bytes);
		g_autofree gchar *location = g_strdup_printf("/jobs/%" G_GINT64_FORMAT, work->plan->job_id);

		axis_web_storage_audit(request, "series on disk %" G_GINT64_FORMAT " files deleted: %u files (%s) into the "
			"recycle folder, job %" G_GINT64_FORMAT, work->title_id, work->plan->take->len, size, work->plan->job_id);
		/* The job's page says what is done, and what was. */
		return axis_web_auth_redirect(request, location);
	}
}

static HtmxResponse *
files_done(
	AxisTv      *self,
	HtmxRequest *request,
	gpointer     data
){
	FilesWork *work = data;
	const gchar *what;

	if (work->title_id > 0)
		return disk_done(request, work);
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
	/* The series is gone: the list says it was removed and that its files
	 * are being deleted, with a link to the job; one that had none to take
	 * is a plain removal. */
	if (work->plan->job_id > 0) {
		g_autofree gchar *location = g_strdup_printf("/series?done=removed_files&job=%" G_GINT64_FORMAT,
			work->plan->job_id);

		return axis_web_auth_redirect(request, location);
	}
	return axis_web_auth_redirect(request, "/series?done=removed");
}

/* POST /series/:id/remove with delete_files=yes (from handle_remove in
 * axis-tv-web.c, which has refused any other mix of the buttons). */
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
		return axis_web_error_respond(request, 400, "Not removed", "Tick the box to confirm. Nothing was removed and "
			"no file was touched.");
	if (!axis_web_title_files_digest_valid(digest))
		return axis_web_error_respond(request, 400, "Not removed", "The form is not complete: open the page again. "
			"Nothing was removed and no file was touched.");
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

static HtmxResponse *
handle_disk_page(
	HtmxRequest *request,
	GHashTable  *params,
	gpointer     user_data
){
	gint64 id = axis_web_storage_param_id(params);
	FilesWork *work;

	if (id <= 0)
		return axis_web_error_respond(request, 404, "Not found", "There is no such series on disk.");
	work = g_new0(FilesWork, 1);
	work->title_id = id;
	work->season = -1;
	return axis_tv_web_dispatch(user_data, request, files_run, files_done, work, files_work_free);
}

static HtmxResponse *
handle_disk_delete(
	HtmxRequest *request,
	GHashTable  *params,
	gpointer     user_data
){
	gint64 id = axis_web_storage_param_id(params);
	const gchar *digest = htmx_request_get_form_value(request, "digest");
	FilesWork *work;

	if (id <= 0)
		return axis_web_error_respond(request, 404, "Not found", "There is no such series on disk.");
	if (!axis_web_storage_form_yes(request, "confirm"))
		return axis_web_error_respond(request, 400, "Not deleted", "Tick the box to confirm.");
	if (!axis_web_title_files_digest_valid(digest))
		return axis_web_error_respond(request, 400, "Not deleted", "The form is not complete: open the page again.");
	work = g_new0(FilesWork, 1);
	work->title_id = id;
	work->season = -1;
	work->post = TRUE;
	work->digest = g_strdup(digest);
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
	axis_web_route_full(web, HTMX_METHOD_GET, "/series/on-disk/:id/delete", AXIS_WEB_ROUTE_ADMIN, handle_disk_page,
		self);
	axis_web_route_full(web, HTMX_METHOD_POST, "/series/on-disk/:id/delete", AXIS_WEB_ROUTE_ADMIN,
		handle_disk_delete, self);
}
