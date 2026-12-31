/*
 * axis-music-web-tags-go-on.c - Tag plans: the page on which a person has a run
 * of Fix tags go on
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 *   GET  /music/tags/runs/:id/go-on   what is left of a run that ended early,
 *                                     and what going on with it does
 *   POST /music/tags/runs/:id/go-on   the person's yes to that page
 *
 * (add-music-module, stage 6, task 8.17; design.md section 13, A run, and one
 * file's write.)  An administrator's.  Neither writes a file: the job
 * music.tags_run does, once it is confirmed (axis_music_fix_go_on_confirm()).
 */

#include "modules/music/axis-music-fix-private.h"

#include <string.h>

#include "web/axis-web-action-row.h"
#include "web/axis-web-auth-private.h"
#include "web/axis-web-browser-private.h"
#include "web/axis-web-place.h"
#include "web/axis-web-private.h"
#include "web/axis-web-storage-private.h"
#include "web/axis-web-titles.h"

#define ADD axis_web_storage_add
#define ID  G_GINT64_FORMAT

typedef struct
{
	gint64            run;
	gboolean          confirm;	/* the post */
	gchar            *digest;
	gchar            *user;
	guint             share;	/* percent */
	AxisMusicFixGoOn  go;
	AxisDbResult     *names;	/* the albums that it goes on with */
	GError           *error;
} GoOnWork;

static void
go_on_work_free(gpointer data)
{
	GoOnWork *work = data;

	g_free(work->digest);
	g_free(work->user);
	axis_music_fix_go_on_clear(&work->go);
	g_clear_pointer(&work->names, axis_db_result_free);
	g_clear_error(&work->error);
	g_free(work);
}

static void
go_on_run(
	AxisMusic *self,
	gpointer   data
){
	GoOnWork *work = data;
	const gchar *params[1] = { NULL };

	if (work->confirm) {
		(void)axis_music_fix_go_on_confirm(self, work->run, work->digest, work->user, &work->error);
		return;
	}
	work->share = axis_music_fix_tags_room_share(self);
	if (!axis_music_fix_go_on_look(self, work->run, &work->go, &work->error) || work->go.batch.ids == NULL)
		return;
	params[0] = work->go.batch.ids;
	(void)axis_db_pool_exec(self->pool, "SELECT a.album_id, t.title FROM music_tag_album a JOIN music_album m ON m.id ="
		" a.album_id JOIN meta_title t ON t.id = m.title_id WHERE a.id = ANY ($1::bigint[]) ORDER BY a.place", 1, params,
		&work->names, &work->error);
}

/* The albums of @rows (the id, the title and, with @why, a reason). */
static HtmxNode *
album_list(
	AxisDbResult *rows,
	gboolean      why
){
	HtmxUl *list = htmx_ul_new();
	guint i;

	for (i = 0; i < axis_db_result_get_n_rows(rows); i++) {
		g_autofree gchar *href = g_strdup_printf("/music/tags/albums/%s", axis_db_result_get_text(rows, i, 0));
		const gchar *words = why ? axis_music_fix_album_reason_words(axis_db_result_get_text(rows, i, 2)) : NULL;
		g_autofree gchar *tail = words != NULL ? g_strdup_printf(": %s", words) : NULL;
		HtmxLi *item = htmx_li_new();

		ADD(item, axis_web_browser_link(href, axis_db_result_get_text(rows, i, 1)));
		if (tail != NULL)
			ADD(item, axis_music_web_tags_words(tail));
		ADD(list, item);
	}
	return HTMX_NODE(list);
}

/* What was confirmed, which stays so. */
static void
add_limits(
	HtmxNode               *card,
	const AxisMusicFixGoOn *go
){
	g_autoptr(GString) text = g_string_new("The fields and the limits stay as they were confirmed. The fields: ");
	gboolean first = TRUE;
	guint i;

	for (i = 0; i < AXIS_MUSIC_FIX_N_GROUPS; i++) {
		if ((go->ask.groups & (1u << i)) == 0)
			continue;
		g_string_append_printf(text, "%s%s", first ? "" : ", ", axis_music_fix_group_label((AxisMusicFixGroup)i));
		first = FALSE;
	}
	g_string_append_c(text, '.');
	if (go->ask.window_start >= 0)
		g_string_append_printf(text, " Axis writes only from %02d:%02d to %02d:%02d.", go->ask.window_start / 60,
			go->ask.window_start % 60, go->ask.window_end / 60, go->ask.window_end % 60);
	if (go->ask.keep_date)
		g_string_append(text, " Each file keeps its date.");
	if (go->ask.partial)
		g_string_append(text, " A file that Axis cannot write stays as it is, and the others of its album are written.");
	ADD(card, axis_web_storage_text(NULL, text->str));
}

static void
add_outcome(
	HtmxNode       *card,
	const GoOnWork *work
){
	const AxisMusicFixGoOn *go = &work->go;
	const guint fits = go->batch.fits + go->batch.waits;
	g_autofree gchar *files = axis_music_web_tags_counted(go->batch.files, "file", "files");
	g_autofree gchar *albums = axis_music_web_tags_counted(go->batch.albums, "album", "albums");
	g_autofree gchar *bytes = axis_web_browser_format_size((guint64)go->batch.bytes);
	g_autofree gchar *time = axis_music_web_tags_time(axis_music_fix_run_seconds(go->batch.bytes, go->batch.files, go->rate_mb));
	g_autofree gchar *said = g_strdup_printf("%s of %s are left to write, %s: %s at %u MB a second.", files, albums, bytes, time,
		go->rate_mb);
	HtmxDetails *details = htmx_details_new();
	HtmxSummary *head = htmx_summary_new();
	HtmxNode *disks;

	ADD(card, axis_web_storage_text(NULL, said));
	if (go->batch.waits > 0) {
		g_autofree gchar *waits = g_strdup_printf("There is room for %u of these albums now. The run waits with %u until Axis "
			"removes originals that it kept, which can take days, and no other run can start in that time.", go->batch.fits,
			go->batch.waits);

		ADD(card, axis_web_storage_text(NULL, waits));
	}
	if (fits < go->batch.albums) {
		g_autofree gchar *leaves = g_strdup_printf("There is no room for %u of these albums, and Axis leaves each of them as it "
			"is.", go->batch.albums - fits);

		ADD(card, axis_web_storage_text("notice", leaves));
	}
	if (go->again > 0) {
		g_autofree gchar *again = g_strdup_printf("The run had come to %u of these albums before, and had left %s as %s, "
			"because there was no room or because another program had a file open. It tries %s again.", go->again,
			go->again == 1 ? "it" : "them", go->again == 1 ? "it was" : "they were", go->again == 1 ? "it" : "them");

		ADD(card, axis_web_storage_text(NULL, again));
	}
	add_limits(card, go);
	ADD(card, axis_web_storage_text(NULL, "Axis compares each album again just before it writes it. An album that changed since "
		"its plan is left as it is, and the run's page says so. Each original stays in the recycle folder of its disk, as "
		"before."));
	htmx_element_add_class(HTMX_ELEMENT(details), "tag-names");
	htmx_node_set_text_content(HTMX_NODE(head), "Show the albums");
	ADD(details, head);
	ADD(details, album_list(work->names, FALSE));
	ADD(card, details);
	ADD(card, axis_web_storage_text(NULL, "Axis measures the room of each disk again:"));
	disks = axis_music_web_fix_disks(&go->batch, work->share);
	if (disks != NULL)
		ADD(card, disks);
}

static HtmxResponse *
go_on_page(
	HtmxRequest    *request,
	const GoOnWork *work
){
	static const gchar title[] = "Go on with this run?";
	const AxisMusicFixGoOn *go = &work->go;
	g_autoptr(HtmxDiv) content = htmx_div_new();
	g_autofree gchar *run = g_strdup_printf("/music/tags/runs/%" ID, work->run);
	g_autofree gchar *here = g_strconcat(run, "/go-on", NULL);
	g_autofree gchar *written = axis_music_web_tags_counted(go->written, "album", "albums");
	g_autofree gchar *files = axis_music_web_tags_counted(go->written_files, "file", "files");
	const guint undone = go->taken_back != NULL ? axis_db_result_get_n_rows(go->taken_back) : 0;
	g_autofree gchar *before = go->written > 0 ? g_strdup_printf("This run wrote %s of %s. Axis does not write them again.", files,
		written) : g_strdup(undone > 0 ? "No album that this run wrote whole stands any more." : "This run has written no album.");
	HtmxNode *heading = HTMX_NODE(htmx_h1_new());
	HtmxNode *card = axis_web_storage_card("What is left");
	AxisWebActionRow *row = axis_web_action_row_new(request);

	htmx_node_set_text_content(heading, title);
	ADD(content, heading);
	ADD(content, axis_web_storage_text("tag-run", go->title));
	htmx_element_add_class(HTMX_ELEMENT(card), "tag-run");
	if (go->undone)
		ADD(card, axis_web_storage_text(NULL, AXIS_MUSIC_FIX_UNDONE));
	else if (go->batch.albums > 0)
		add_outcome(card, work);
	else
		ADD(card, axis_web_storage_text(NULL, "Nothing: this run has no album left that Axis can write as it was confirmed. To "
			"write other albums, compare them again."));
	ADD(content, card);
	if (go->out > 0) {
		g_autofree gchar *albums = axis_music_web_tags_counted(go->out, "album that the run did not come to stays",
			"albums that the run did not come to stay");
		g_autofree gchar *said = g_strdup_printf("%s out of it. Since the run ended, %s compared again, skipped or changed, "
			"another run took %s, or %s library folder was removed.", albums, go->out == 1 ? "it was" : "they were",
			go->out == 1 ? "it" : "them", go->out == 1 ? "its" : "their");
		HtmxNode *outs = axis_web_storage_card("What stays out");

		htmx_element_add_class(HTMX_ELEMENT(outs), "tag-run");
		ADD(outs, axis_web_storage_text(NULL, said));
		if (axis_db_result_get_n_rows(go->outs) > 0)
			ADD(outs, album_list(go->outs, TRUE));
		ADD(content, outs);
	}
	card = axis_web_storage_card("What was written already");
	htmx_element_add_class(HTMX_ELEMENT(card), "tag-run");
	ADD(card, axis_web_storage_text(NULL, before));
	if (undone > 0) {
		g_autofree gchar *albums = axis_music_web_tags_counted(undone, "album that this run wrote was undone",
			"albums that this run wrote were undone");
		g_autofree gchar *said = g_strdup_printf("%s, whole or in part. Axis leaves %s out, and changes nothing in %s. To write "
			"%s, compare %s again.", albums, undone == 1 ? "it" : "them", undone == 1 ? "it" : "them", undone == 1 ? "it" : "them",
			undone == 1 ? "it" : "them");

		ADD(card, axis_web_storage_text(NULL, said));
		ADD(card, album_list(go->taken_back, TRUE));
	}
	if (!go->undone)
		ADD(card, axis_web_storage_text(NULL, "It stays one run: Undo this run takes back what it wrote before and what it "
			"writes now, while Axis has the originals."));
	ADD(content, card);
	if (go->batch.albums > 0 && go->blocked != NULL && !go->undone) {
		g_autofree gchar *said = g_strdup_printf("This run cannot go on now. %s", go->blocked);

		ADD(content, axis_web_storage_text("notice", said));
	}
	axis_web_action_row_link(row, AXIS_WEB_ACTION_PLAIN, run, "Leave the run as it is");
	if (go->blocked == NULL) {
		HtmxNode *form = axis_web_action_row_post(row, AXIS_WEB_ACTION_MAIN, here, "Go on");

		ADD(form, axis_web_auth_hidden("digest", go->batch.digest));
	}
	ADD(content, axis_web_action_row_end(row));
	return axis_web_page_respond(request, title, HTMX_NODE(content));
}

static HtmxResponse *
go_on_done(
	AxisMusic   *self,
	HtmxRequest *request,
	gpointer     data
){
	GoOnWork *work = data;
	g_autofree gchar *run = g_strdup_printf("/music/tags/runs/%" ID, work->run);

	(void)self;
	if (g_error_matches(work->error, AXIS_MUSIC_ERROR, AXIS_MUSIC_ERROR_NOT_FOUND))
		return axis_web_error_respond(request, 404, "Not found", work->error->message);
	if (g_error_matches(work->error, AXIS_MUSIC_ERROR, AXIS_MUSIC_ERROR_EXPIRED))
		return axis_web_place_redirect(request, run, "go-on-changed", NULL);
	/* (The second post of a double click finds the run going on.) */
	if (g_error_matches(work->error, AXIS_MUSIC_ERROR, AXIS_MUSIC_ERROR_IN_FLIGHT))
		return axis_web_place_redirect(request, run, "undo-goes-on", NULL);
	if (work->error != NULL && work->error->domain == AXIS_MUSIC_ERROR)
		return axis_web_error_respond(request, 409, "Nothing is written", work->error->message);
	if (work->error != NULL)
		return axis_web_internal_error(request, work->error);
	if (work->confirm) {
		axis_web_storage_audit(request, "Fix tags: run %" ID " confirmed to go on", work->run);
		return axis_web_place_redirect(request, run, "go-on-started", NULL);
	}
	if (!work->go.ended)
		return axis_web_place_redirect(request, run, "undo-goes-on", NULL);
	return go_on_page(request, work);
}

static HtmxResponse *
open_go_on(
	HtmxRequest *request,
	GHashTable  *params,
	AxisMusic   *self,
	gboolean     confirm
){
	const gchar *text = params != NULL ? g_hash_table_lookup(params, "id") : NULL;
	const gchar *digest = confirm ? htmx_request_get_form_value(request, "digest") : NULL;
	const gchar *user = axis_web_request_get_username(request);
	guint64 id = 0;
	GoOnWork *work;

	if (text == NULL || strlen(text) > 18 || !g_ascii_string_to_unsigned(text, 10, 1, G_MAXINT64, &id, NULL))
		return axis_web_error_respond(request, 404, "Not found", "There is nothing at this address.");
	if (confirm && (digest == NULL || digest[0] == '\0'))
		return axis_web_error_respond(request, 400, "Nothing is written", "Open the page Go on again, and confirm it there.");
	work = g_new0(GoOnWork, 1);
	work->run = (gint64)id;
	work->confirm = confirm;
	work->digest = g_strdup(digest);
	work->user = g_strdup(user != NULL && user[0] != '\0' ? user : "an administrator");
	return axis_music_web_dispatch(self, request, go_on_run, go_on_done, work, go_on_work_free);
}

static HtmxResponse *
handle_page(HtmxRequest *request, GHashTable *params, gpointer user_data)
{
	return open_go_on(request, params, user_data, FALSE);
}

static HtmxResponse *
handle_go_on(HtmxRequest *request, GHashTable *params, gpointer user_data)
{
	return open_go_on(request, params, user_data, TRUE);
}

void
axis_music_web_tags_go_on_register(
	AxisMusic *self,
	AxisWeb   *web
){
	axis_web_route_full(web, HTMX_METHOD_GET, "/music/tags/runs/:id/go-on", AXIS_WEB_ROUTE_ADMIN, handle_page, self);
	axis_web_route_full(web, HTMX_METHOD_POST, "/music/tags/runs/:id/go-on", AXIS_WEB_ROUTE_ADMIN, handle_go_on, self);
}
