/*
 * axis-tv-web-youtube.c - an episode given a YouTube video
 * (youtube-episode)
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 *   GET  /series/:id/youtube?episode=N   the episode, and the box for a
 *                                        video's address (or why not now);
 *                                        writes nothing, runs no program
 *   POST /series/:id/youtube/look        episode=, address=: the video looked
 *                                        up (yt-dlp asked what it is, nothing
 *                                        downloaded) beside the episode, and
 *                                        the confirmation
 *   POST /series/:id/youtube/pick        episode=, video=, digest=: the pick,
 *                                        confirmed: the video is queued for
 *                                        the episode, whose import takes it
 *
 * All an administrator's (AXIS_WEB_ROUTE_ADMIN, and the shell's CSRF check
 * for the posts).  What YouTube and yt-dlp said is set as text.  A
 * confirmation made after what it showed changed, or while something holds
 * the pick back now, fetches nothing and says why with status 409.
 */

#include "modules/tv/axis-tv-web.h"

#include <string.h>

#include "core/axis-size.h"
#include "web/axis-web-auth-private.h"
#include "web/axis-web-browser-private.h"
#include "web/axis-web-storage-private.h"
#include "web/axis-web-text.h"

#define ADD axis_web_storage_add

typedef enum
{
	STEP_PAGE,
	STEP_LOOK,
	STEP_PICK
} Step;

typedef struct
{
	Step               step;
	gint64             series_id;
	gint64             episode_id;
	gchar             *address;
	gchar             *video_id;
	gchar             *digest;
	gchar             *user;
	AxisTvYoutubePick *pick;
	gchar             *problem;	/* the pick's refusal */
	gint64             grab_id;
	GError            *error;
} YoutubeWork;

static void
youtube_work_free(gpointer data)
{
	YoutubeWork *work = data;

	g_free(work->address);
	g_free(work->video_id);
	g_free(work->digest);
	g_free(work->user);
	axis_tv_youtube_pick_free(work->pick);
	g_free(work->problem);
	g_clear_error(&work->error);
	g_free(work);
}

static void
youtube_run(
	AxisTv   *self,
	gpointer  data
){
	YoutubeWork *work = data;

	switch (work->step) {
	case STEP_LOOK:
		axis_tv_youtube_look(self, work->series_id, work->episode_id, work->address, work->user, &work->pick,
			&work->error);
		break;
	case STEP_PICK:
		if (!axis_tv_youtube_confirm(self, work->series_id, work->episode_id, work->video_id, work->digest, work->user,
		        &work->grab_id, &work->problem, &work->error))
			break;
		/* The page again, as it is now (refused), or the episode's season to
		 * go back to (queued). */
		axis_tv_youtube_episode(self, work->series_id, work->episode_id, &work->pick, &work->error);
		break;
	default:
		axis_tv_youtube_episode(self, work->series_id, work->episode_id, &work->pick, &work->error);
		break;
	}
}

static gchar *
length_words(gint64 seconds)
{
	if (seconds < 0)
		return g_strdup("Not known");
	if (seconds >= 3600)
		return g_strdup_printf("%" G_GINT64_FORMAT " h %02" G_GINT64_FORMAT " min", seconds / 3600,
			(seconds % 3600) / 60);
	return g_strdup_printf("%" G_GINT64_FORMAT " min %02" G_GINT64_FORMAT " s", seconds / 60, seconds % 60);
}

/* The episode as the data has it. */
static HtmxNode *
episode_card(const AxisTvYoutubePick *pick)
{
	HtmxNode *card = axis_web_storage_card("The episode");
	HtmxNode *facts = axis_web_browser_facts_new();
	g_autofree gchar *runtime = pick->runtime_minutes > 0 ? g_strdup_printf("%d min", pick->runtime_minutes) :
		g_strdup("Not known");

	htmx_element_set_id(HTMX_ELEMENT(card), "youtube-episode");
	axis_web_browser_fact(facts, "Series", pick->series_label);
	axis_web_browser_fact(facts, "Episode", pick->episode_label);
	axis_web_browser_fact(facts, "Title", pick->episode_title != NULL ? pick->episode_title : "Untitled");
	axis_web_browser_fact(facts, "Aired", pick->air_date != NULL ? pick->air_date : "Not known");
	axis_web_browser_fact(facts, "Runtime", runtime);
	ADD(card, facts);
	return card;
}

/* The box for a video's address. */
static HtmxNode *
address_card(
	HtmxRequest             *request,
	const AxisTvYoutubePick *pick,
	const gchar             *address
){
	HtmxNode *card = axis_web_storage_card(pick->video != NULL ? "Another video" : "The video");
	g_autofree gchar *action = g_strdup_printf("/series/%" G_GINT64_FORMAT "/youtube/look", pick->series_id);
	g_autofree gchar *episode = g_strdup_printf("%" G_GINT64_FORMAT, pick->episode_id);
	HtmxNode *form = axis_web_auth_post_form(request, action);

	htmx_element_add_class(HTMX_ELEMENT(form), "form");
	ADD(form, axis_web_auth_hidden("episode", episode));
	ADD(form, axis_web_storage_text_field("youtube-address", "Address of the video", "address",
		address != NULL ? address : "", "https://www.youtube.com/watch?v=...",
		"One video's address, or its id alone (the 11 characters after v=). Axis first shows what it is beside the "
		"episode; nothing is downloaded until you confirm."));
	ADD(form, axis_web_auth_button("Look it up", NULL));
	ADD(card, form);
	return card;
}

/* What was looked up, beside the episode, and the confirmation. */
static HtmxNode *
video_card(
	HtmxRequest             *request,
	const AxisTvYoutubePick *pick
){
	const AxisYoutubeVideo *video = pick->video;
	HtmxNode *card = axis_web_storage_card("This video");
	HtmxNode *facts = axis_web_browser_facts_new();
	g_autofree gchar *length = length_words(video->duration_s);
	g_autofree gchar *size = video->expected_bytes > 0 ? axis_size_format((guint64)video->expected_bytes) : NULL;
	g_autofree gchar *about = size != NULL ? g_strdup_printf("About %s", size) :
		g_strdup("Not known until it is downloaded");

	htmx_element_set_id(HTMX_ELEMENT(card), "youtube-video");
	axis_web_browser_fact(facts, "Title", video->title);
	axis_web_browser_fact(facts, "Channel", video->channel);
	axis_web_browser_fact(facts, "Uploaded", video->upload_date != NULL ? video->upload_date : "Not known");
	axis_web_browser_fact(facts, "Length", length);
	axis_web_browser_fact(facts, "Video", video->video_id);
	axis_web_browser_fact(facts, "What is taken", video->format_note != NULL ? video->format_note :
		"The best picture and sound within the limit");
	axis_web_browser_fact(facts, "Size", about);
	ADD(card, facts);
	if (pick->refused != NULL)
		return card;
	if (pick->length_note != NULL)
		ADD(card, axis_web_storage_text("notice notice-warning", pick->length_note));
	{
		g_autofree gchar *what = g_strdup_printf("Confirm, and Axis downloads it as YouTube serves it (nothing "
			"re-encoded or cut) and imports it as the file of %s, in the series' folder and under its naming, with "
			"YouTube in the file's name. The episode is then in flight: no search grabs a release for it. Its file is "
			"kept by hand: Axis never replaces it by itself.", pick->episode_label);
		g_autofree gchar *action = g_strdup_printf("/series/%" G_GINT64_FORMAT "/youtube/pick", pick->series_id);
		g_autofree gchar *episode = g_strdup_printf("%" G_GINT64_FORMAT, pick->episode_id);
		g_autofree gchar *label = g_strdup_printf("Download it for %s", pick->episode_label);
		HtmxNode *form = axis_web_auth_post_form(request, action);

		ADD(card, axis_web_storage_text("help", what));
		htmx_element_add_class(HTMX_ELEMENT(form), "form");
		ADD(form, axis_web_auth_hidden("episode", episode));
		ADD(form, axis_web_auth_hidden("video", video->video_id));
		ADD(form, axis_web_auth_hidden("digest", pick->digest));
		ADD(form, axis_web_auth_button(label, "button-primary"));
		ADD(card, form);
	}
	return card;
}

static HtmxResponse *
youtube_page(
	HtmxRequest       *request,
	const YoutubeWork *work
){
	const AxisTvYoutubePick *pick = work->pick;
	g_autoptr(HtmxDiv) content = htmx_div_new();
	HtmxHeading *h1 = htmx_h1_new();
	g_autofree gchar *title = g_strdup_printf("A YouTube video for %s: %s", pick->episode_label, pick->series_label);
	g_autofree gchar *back = g_strdup_printf("/series/%" G_GINT64_FORMAT "?season=%d#episode-%" G_GINT64_FORMAT,
		pick->series_id, pick->season, pick->episode_id);
	HtmxResponse *response;
	/* Another video may be looked up unless YouTube or the episode holds it
	 * back. */
	gboolean held = pick->blocked != NULL || (pick->refused != NULL && !pick->refused_video);

	htmx_node_set_text_content(HTMX_NODE(h1), title);
	ADD(content, h1);
	ADD(content, axis_web_page_intro("Give this episode a video from YouTube, when its file is not to be had from "
		"your indexers. Axis looks the video up first and shows it beside the episode; nothing is downloaded until "
		"you confirm."));
	if (work->problem != NULL)
		ADD(content, axis_web_auth_notice(TRUE, work->problem));
	if (pick->blocked != NULL) {
		ADD(content, axis_web_storage_text("notice notice-warning", pick->blocked));
		ADD(content, axis_web_browser_link("/admin/youtube", "YouTube downloader"));
	} else if (pick->refused != NULL && work->problem == NULL) {
		ADD(content, axis_web_storage_text("notice notice-warning", pick->refused));
	}
	ADD(content, episode_card(pick));
	if (pick->video != NULL)
		ADD(content, video_card(request, pick));
	if (!held)
		ADD(content, address_card(request, pick, work->address));
	ADD(content, axis_web_browser_link(back, "Back to the series"));
	response = axis_web_page_respond(request, title, HTMX_NODE(content));
	if (work->problem != NULL)
		htmx_response_set_status(response, 409);
	else if (work->step == STEP_LOOK && pick->refused != NULL && pick->video == NULL && pick->blocked == NULL &&
	         pick->refused_video)
		htmx_response_set_status(response, 400);
	return response;
}

static HtmxResponse *
youtube_done(
	AxisTv      *self,
	HtmxRequest *request,
	gpointer     data
){
	YoutubeWork *work = data;

	if (work->error != NULL)
		return axis_web_internal_error(request, work->error);
	if (work->step == STEP_PICK && work->problem == NULL) {
		g_autofree gchar *location = NULL;
		gint season = work->pick != NULL ? work->pick->season : 0;

		axis_web_storage_audit(request, "series %" G_GINT64_FORMAT " episode %" G_GINT64_FORMAT ": YouTube video %s "
			"picked (grab %" G_GINT64_FORMAT ")", work->series_id, work->episode_id, work->video_id, work->grab_id);
		/* Back to the episode's row, its season open. */
		location = g_strdup_printf("/series/%" G_GINT64_FORMAT "?season=%d&done=youtube#episode-%" G_GINT64_FORMAT,
			work->series_id, season, work->episode_id);
		return axis_web_auth_redirect(request, location);
	}
	if (work->pick == NULL)
		return axis_web_error_respond(request, 404, "Not found", "There is no such episode of this series.");
	return youtube_page(request, work);
}

/* ── The handlers ───────────────────────────────────────────────── */

/* The YouTube module switched off on the Modules page: its fetch job would
 * not run, so nothing is offered or asked. */
static HtmxResponse *
module_off(HtmxRequest *request)
{
	AxisWeb *web = axis_web_from_request(request);
	AxisModuleRegistry *registry = web != NULL ? axis_web_get_registry(web) : NULL;

	if (registry == NULL || axis_module_registry_is_enabled(registry, AXIS_YOUTUBE_MODULE_ID))
		return NULL;
	return axis_web_error_respond(request, 409, "YouTube is switched off", "The YouTube module is switched off, so "
		"nothing is downloaded from YouTube. An administrator switches it on under System, General, Modules.");
}

static gboolean
read_id(
	const gchar *text,
	gint64      *id
){
	guint64 value = 0;

	if (text == NULL || !g_ascii_string_to_unsigned(text, 10, 1, G_MAXINT64, &value, NULL))
		return FALSE;
	*id = (gint64)value;
	return TRUE;
}

static HtmxResponse *
handle_page(
	HtmxRequest *request,
	GHashTable  *params,
	gpointer     user_data
){
	YoutubeWork *work;
	HtmxResponse *refused;
	gint64 id = axis_web_storage_param_id(params);
	gint64 episode = 0;

	if (id <= 0)
		return axis_web_error_respond(request, 404, "Not found", "There is no such series.");
	if (!read_id(htmx_request_get_query_param(request, "episode"), &episode))
		return axis_web_error_respond(request, 400, "Not shown", "Say which episode.");
	if ((refused = module_off(request)) != NULL)
		return refused;
	work = g_new0(YoutubeWork, 1);
	work->step = STEP_PAGE;
	work->series_id = id;
	work->episode_id = episode;
	return axis_tv_web_dispatch(user_data, request, youtube_run, youtube_done, work, youtube_work_free);
}

static HtmxResponse *
handle_look(
	HtmxRequest *request,
	GHashTable  *params,
	gpointer     user_data
){
	YoutubeWork *work;
	HtmxResponse *refused;
	gint64 id = axis_web_storage_param_id(params);
	gint64 episode = 0;
	const gchar *address = htmx_request_get_form_value(request, "address");

	if (id <= 0)
		return axis_web_error_respond(request, 404, "Not found", "There is no such series.");
	if (!read_id(htmx_request_get_form_value(request, "episode"), &episode))
		return axis_web_error_respond(request, 400, "Not looked up", "Say which episode.");
	if ((refused = module_off(request)) != NULL)
		return refused;
	work = g_new0(YoutubeWork, 1);
	work->step = STEP_LOOK;
	work->series_id = id;
	work->episode_id = episode;
	/* Read strictly by the YouTube downloader; kept only to show it again. */
	work->address = address != NULL && strlen(address) <= 2048 ? g_strdup(address) : g_strdup("");
	work->user = g_strdup(axis_web_request_get_username(request));
	return axis_tv_web_dispatch(user_data, request, youtube_run, youtube_done, work, youtube_work_free);
}

static HtmxResponse *
handle_pick(
	HtmxRequest *request,
	GHashTable  *params,
	gpointer     user_data
){
	YoutubeWork *work;
	HtmxResponse *refused;
	gint64 id = axis_web_storage_param_id(params);
	gint64 episode = 0;
	const gchar *video = htmx_request_get_form_value(request, "video");
	const gchar *digest = htmx_request_get_form_value(request, "digest");

	if (id <= 0)
		return axis_web_error_respond(request, 404, "Not found", "There is no such series.");
	if (!read_id(htmx_request_get_form_value(request, "episode"), &episode) || video == NULL || digest == NULL ||
	    strlen(video) > 64 || strlen(digest) > 128)
		return axis_web_error_respond(request, 400, "Not downloaded", "The form is not complete: look the video up "
			"again.");
	if ((refused = module_off(request)) != NULL)
		return refused;
	work = g_new0(YoutubeWork, 1);
	work->step = STEP_PICK;
	work->series_id = id;
	work->episode_id = episode;
	work->video_id = g_strdup(video);
	work->digest = g_strdup(digest);
	work->user = g_strdup(axis_web_request_get_username(request));
	return axis_tv_web_dispatch(user_data, request, youtube_run, youtube_done, work, youtube_work_free);
}

void
axis_tv_web_register_youtube(
	AxisTv  *self,
	AxisWeb *web
){
	axis_web_route_full(web, HTMX_METHOD_GET, "/series/:id/youtube", AXIS_WEB_ROUTE_ADMIN, handle_page, self);
	axis_web_route_full(web, HTMX_METHOD_POST, "/series/:id/youtube/look", AXIS_WEB_ROUTE_ADMIN, handle_look, self);
	axis_web_route_full(web, HTMX_METHOD_POST, "/series/:id/youtube/pick", AXIS_WEB_ROUTE_ADMIN, handle_pick, self);
}
