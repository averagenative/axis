/*
 * axis-web-imports-play.c - watching a file of a download before deciding
 * what to do with its import: the "Play" link beside each video file, and
 * the page with the player
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * GET /imports/:id/files/:position/play is the page, AXIS_WEB_ROUTE_ADMIN,
 * like every route that reads a download's files.  It writes nothing.  The
 * file is named by the import's number and the file's position in the
 * import's own list, never by a path; the import module opens it as the
 * import does (axis_import_play_open()) to say whether it is there as the
 * import read it, and the page shows the player only then.  The bytes come
 * from /imports/:id/files/:position/stream (axis-web-preview.c), which
 * checks all of it again and shares the streaming, the limits and the
 * headers with the library's players.
 *
 * Names from the disk, the release and the title are set as text.
 */

#include "web/axis-web-imports-private.h"

#include <string.h>

#include "core/axis-size.h"
#include "web/axis-web-auth-private.h"
#include "web/axis-web-browser-private.h"
#include "web/axis-web-storage-private.h"

#define ADD axis_web_storage_add

HtmxNode *
axis_web_imports_play_link(
	AxisWebImports *self,
	HtmxRequest    *request,
	gint64          import_id,
	gint            position,
	const gchar    *state,
	gboolean        files_left,
	const gchar    *kind,
	const gchar    *path
){
	g_autofree gchar *href = NULL;
	const gchar *why = NULL;
	HtmxA *link;

	if (self->preview == NULL || !axis_web_request_is_admin(request) ||
	    !axis_import_play_state_allows(state, files_left) || g_strcmp0(kind, "video") != 0)
		return NULL;
	if (!axis_import_play_file_ok(kind, path, &why))
		return axis_web_storage_text("range-detail", why != NULL ? why : "It does not play alone.");
	href = g_strdup_printf("/imports/%" G_GINT64_FORMAT "/files/%d/play", import_id, position);
	link = htmx_a_new_with_href(href);
	htmx_element_add_class(HTMX_ELEMENT(link), "button");
	htmx_element_add_class(HTMX_ELEMENT(link), "button-small");
	htmx_node_set_text_content(HTMX_NODE(link), "Play");
	return HTMX_NODE(link);
}

/* ── The page ───────────────────────────────────────────────────── */

typedef struct
{
	gint64              id;
	gint                position;
	AxisImportPlayInfo *info;
	GError             *error;
} PlayWork;

static void
play_work_free(gpointer data)
{
	PlayWork *work = data;

	axis_import_play_info_free(work->info);
	g_clear_error(&work->error);
	g_free(work);
}

static void
play_run(
	AxisWebImports *self,
	gpointer        data
){
	PlayWork *work = data;

	/* Opened, to say whether it is there as the import read it; the
	 * descriptor is not kept (the stream opens it again). */
	axis_import_play_open(self->import, work->id, work->position, FALSE, &work->info, NULL, NULL, &work->error);
}

static gchar *
minutes_text(gint64 ms)
{
	gint64 minutes = (ms + 30000) / 60000;

	if (ms <= 0)
		return NULL;
	if (ms < 60000)
		return g_strdup_printf("%" G_GINT64_FORMAT " s", (ms + 500) / 1000);
	if (minutes >= 60)
		return g_strdup_printf("%" G_GINT64_FORMAT " h %02" G_GINT64_FORMAT " min", minutes / 60, minutes % 60);
	return g_strdup_printf("%" G_GINT64_FORMAT " min", minutes);
}

/* What was read from the file, and, for a series' file, the episode and
 * its runtime beside the file's. */
static HtmxNode *
facts_card(const AxisImportPlayInfo *info)
{
	HtmxNode *card = axis_web_storage_card("The file");
	HtmxNode *facts = axis_web_browser_facts_new();
	g_autofree gchar *size = axis_size_format((guint64)MAX(info->size, 0));
	g_autofree gchar *runs = minutes_text(info->duration_ms);
	g_autofree gchar *should = minutes_text(info->expected_ms);
	g_autofree gchar *picture = NULL;

	htmx_element_set_id(HTMX_ELEMENT(card), "import-play-file");
	axis_web_browser_fact_node(facts, "Import", axis_web_breakable(info->title_label != NULL ? info->title_label : ""));
	if (info->release_name != NULL)
		axis_web_browser_fact_node(facts, "Release", axis_web_breakable(info->release_name));
	axis_web_browser_fact_node(facts, "File", axis_web_browser_name_node(info->path[0] != '\0' ? info->path :
		info->name));
	axis_web_browser_fact(facts, "Size", size);
	if (info->width > 0 && info->height > 0 && info->video_codec != NULL)
		picture = g_strdup_printf("%dx%d, %s", info->width, info->height, info->video_codec);
	else if (info->video_codec != NULL)
		picture = g_strdup(info->video_codec);
	if (runs != NULL)
		axis_web_browser_fact(facts, "The file runs", runs);
	if (picture != NULL)
		axis_web_browser_fact(facts, "Picture", picture);
	if (info->unit_label != NULL) {
		axis_web_browser_fact(facts, "Axis reads its name as", info->unit_label);
		axis_web_browser_fact(facts, "That episode should run", should != NULL ? should : "not known");
	}
	ADD(card, facts);
	return card;
}

static HtmxResponse *
play_done(
	AxisWebImports *self,
	HtmxRequest    *request,
	gpointer        data
){
	PlayWork *work = data;
	const AxisImportPlayInfo *info = work->info;
	g_autofree gchar *back = g_strdup_printf("/imports/%" G_GINT64_FORMAT, work->id);
	g_autoptr(HtmxDiv) content = htmx_div_new();
	HtmxHeading *title = htmx_h1_new();
	HtmxResponse *response;
	HtmxP *crumbs = htmx_p_new();

	if (work->error != NULL)
		return axis_web_internal_error(request, work->error);
	if (info == NULL || info->status == AXIS_IMPORT_PLAY_NO_SUCH)
		return axis_web_error_respond(request, 404, "Not found", "There is no such file in this import.");

	ADD(crumbs, axis_web_browser_link(back, "Back to the import"));
	ADD(content, crumbs);
	htmx_node_set_text_content(HTMX_NODE(title), "Watch a file of this download");
	ADD(content, title);
	ADD(content, axis_web_page_intro("Watch the file as it is on the disk before you decide what to do with this "
		"import. Nothing is changed by watching."));
	ADD(content, facts_card(info));
	{
		HtmxNode *card = axis_web_storage_card("Play");

		htmx_element_set_id(HTMX_ELEMENT(card), "import-play");
		if (info->status == AXIS_IMPORT_PLAY_OK) {
			ADD(card, axis_web_preview_import_player(info));
		} else {
			HtmxNode *notice = axis_web_auth_notice(TRUE, info->message != NULL ? info->message :
				"Axis does not play this file.");

			ADD(card, notice);
		}
		ADD(content, card);
	}
	ADD(content, axis_web_browser_link(back, "Back to the import"));
	response = axis_web_page_respond(request, "Watch a file of this download", HTMX_NODE(content));
	return response;
}

static HtmxResponse *
handle_play(
	HtmxRequest *request,
	GHashTable  *params,
	gpointer     user_data
){
	gint64 id = axis_web_storage_param_id(params);
	gint position = 0;
	PlayWork *work;

	if (id <= 0 || !axis_web_preview_param_position(params, &position))
		return axis_web_error_respond(request, 404, "Not found", "There is no such file in this import.");
	work = g_new0(PlayWork, 1);
	work->id = id;
	work->position = position;
	return axis_web_imports_dispatch(user_data, request, play_run, play_done, work, play_work_free);
}

void
axis_web_imports_register_play(
	AxisWebImports *self,
	AxisWeb        *web
){
	axis_web_route_full(web, HTMX_METHOD_GET, "/imports/:id/files/:position/play", AXIS_WEB_ROUTE_ADMIN, handle_play,
		self);
}
