/*
 * axis-music-web-replace.c - the page on which a person has a download that
 * they grabbed themselves replace the files of an album
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 *   GET  /music/replace/:id   what replacing the album's files with those of
 *                             import :id does, file by file, or why it cannot
 *   POST /music/replace/:id   the person's yes to that page
 *
 * (add-music-module, stage 8, task 8.15; design.md section 13.)  An
 * administrator's.  Neither moves a file: the import does, once it is
 * confirmed (axis_music_replace_confirm()).  Nothing else in Axis replaces a
 * song's file: there is no upgrade by itself.
 */

#include "modules/music/axis-music-private.h"

#include <string.h>

#include "core/axis-size.h"
#include "web/axis-web-action-row.h"
#include "web/axis-web-auth-private.h"
#include "web/axis-web-browser-private.h"
#include "web/axis-web-place.h"
#include "web/axis-web-private.h"
#include "web/axis-web-storage-private.h"
#include "web/axis-web-table.h"
#include "web/axis-web-text.h"

#define ADD axis_web_storage_add

typedef struct
{
	gint64            import;
	gboolean          confirm;	/* the post */
	gchar            *digest;
	gchar            *user;
	AxisMusicReplace *plan;	/* nullable */
	GError           *error;
} ReplaceWork;

static void
replace_work_free(gpointer data)
{
	ReplaceWork *work = data;

	g_free(work->digest);
	g_free(work->user);
	axis_music_replace_free(work->plan);
	g_clear_error(&work->error);
	g_free(work);
}

static void
replace_run(
	AxisMusic *self,
	gpointer   data
){
	ReplaceWork *work = data;

	if (!work->confirm) {
		(void)axis_music_replace_read(self, work->import, &work->plan, &work->error);
		return;
	}
	if (!axis_music_replace_confirm(self, work->import, work->digest, work->user, &work->error) &&
	    g_error_matches(work->error, AXIS_MUSIC_ERROR, AXIS_MUSIC_ERROR_EXPIRED))
		(void)axis_music_replace_read(self, work->import, &work->plan, NULL);
}

/* A cell of a file: its place, and its format and size under it. */
static HtmxNode *
file_cell(
	const gchar *name,
	const gchar *format,
	guint64      bytes,
	const gchar *gets
){
	HtmxNode *cell = HTMX_NODE(htmx_td_new());
	HtmxNode *place = HTMX_NODE(htmx_bdi_new());
	g_autofree gchar *size = axis_size_format(bytes);
	g_autofree gchar *facts = g_strdup_printf("%s, %s", format != NULL ? format : "format not known", size);

	ADD(place, axis_web_breakable(name != NULL ? name : "?"));
	ADD(cell, place);
	ADD(cell, axis_web_storage_text("help", facts));
	if (gets != NULL) {
		HtmxNode *line = axis_web_storage_text("help", "Becomes ");
		HtmxNode *named = HTMX_NODE(htmx_bdi_new());

		ADD(named, axis_web_breakable(gets));
		ADD(line, named);
		ADD(cell, line);
	}
	return cell;
}

static HtmxNode *
songs_table(const AxisMusicReplace *plan)
{
	static const AxisWebColumn columns[] = {
		{ "Song", AXIS_WEB_COL_NAME },
		{ "The file that goes", AXIS_WEB_COL_WIDE },
		{ "The file that comes", AXIS_WEB_COL_WIDE },
		{ NULL, AXIS_WEB_COL_NAME }
	};
	HtmxNode *table = axis_web_table_new("music-replace", columns);
	HtmxNode *body = HTMX_NODE(htmx_tbody_new());
	guint i;

	for (i = 0; i < plan->songs->len; i++) {
		const AxisMusicReplaceSong *song = g_ptr_array_index(plan->songs, i);
		HtmxNode *row = HTMX_NODE(htmx_tr_new());

		ADD(row, htmx_td_new_with_text(song->label));
		ADD(row, file_cell(song->old_name, song->old_format, song->old_size, NULL));
		ADD(row, file_cell(song->new_name, song->new_format, song->new_size, song->named));
		ADD(body, row);
	}
	ADD(table, body);
	return table;
}

static void
add_outcome(
	HtmxNode               *card,
	const AxisMusicReplace *plan
){
	const guint n = plan->songs->len;
	const gboolean one = n == 1;
	g_autofree gchar *kept = axis_music_kept_for(plan->kept_s);
	g_autofree gchar *old_size = axis_size_format(plan->old_size);
	g_autofree gchar *new_size = axis_size_format(plan->new_size);
	g_autofree gchar *what = g_strdup_printf("The %u file%s of %s (%s) go%s, and the %u file%s of this download (%s) "
		"take%s %s place, song by song, in %s of the library folder %s.", n, one ? "" : "s", plan->label, old_size,
		one ? "es" : "", n, one ? "" : "s", new_size, one ? "s" : "", one ? "its" : "their", plan->folder,
		plan->root_name);
	g_autofree gchar *goes = g_strdup_printf("Axis moves the file%s that go%s to the recycle folder of %s "
		"(.axis-recycle at its top), keeps %s there for %s, and then deletes %s for good. Until then you can get %s back "
		"by hand: this import's page lists where each file is, and you copy it from there. Axis has no button that puts "
		"%s back.", one ? "" : "s", one ? "es" : "", plan->disks->len == 1 ? "the disk" : "each disk", one ? "it" : "them",
		kept, one ? "it" : "them", one ? "it" : "them", one ? "it" : "them");

	ADD(card, axis_web_storage_text(NULL, what));
	ADD(card, axis_web_storage_text(NULL, goes));
	ADD(card, axis_web_storage_text(NULL, plan->tags ? "Tags: Axis writes its tags into the new files as it files them, as in "
		"every import of music." : "Tags: the new files keep the tags that they "
		"have. Writing tags is off for music that Axis imports."));
	if (plan->originals > 0) {
		g_autofree gchar *day = axis_music_kept_for(MAX(plan->kept_s, 86400));
		g_autofree gchar *text = g_strdup_printf("Fix tags: the recycle folder also keeps %u original file%s of these songs, from "
			"before Fix tags wrote new tags. Axis deletes %s for good too, %s after the songs are replaced or later. You cannot undo "
			"what Fix tags wrote to these songs after this.", plan->originals, plan->originals == 1 ? "" : "s", plan->originals == 1 ?
			"it" : "them", day);

		ADD(card, axis_web_storage_text(NULL, text));
	}
	ADD(card, axis_web_storage_text(NULL, "Names: each new file gets the name that the table shows. The songs stay the same "
		"songs in Axis, with their history. Other files in the album's folder, such as covers and lyrics, stay."));
	ADD(card, axis_web_storage_text(NULL, "The download: Axis takes its files as in every import. Files taken from a "
		"download, in Settings, Imports, says whether they move or stay."));
	ADD(card, axis_web_storage_text(NULL, "All or nothing: Axis first makes every new file ready on the disk, and replaces "
		"none if one of them fails. If Axis or a disk stops after the first song is replaced, each song has one whole "
		"file, the old one or the new one, and Axis finishes the rest when it can. Until then, Rename albums and Fix tags "
		"leave this album alone, and so do their undos."));
}

static HtmxResponse *
replace_page(
	HtmxRequest            *request,
	const AxisMusicReplace *plan,
	gboolean                changed
){
	static const gchar title[] = "Replace this album's files with these?";
	g_autoptr(HtmxDiv) content = htmx_div_new();
	g_autofree gchar *back = g_strdup_printf("/imports/%" G_GINT64_FORMAT, plan->import_id);
	g_autofree gchar *here = g_strdup_printf("/music/replace/%" G_GINT64_FORMAT, plan->import_id);
	HtmxNode *heading = HTMX_NODE(htmx_h1_new());
	HtmxNode *card = axis_web_storage_card("What happens");
	AxisWebActionRow *row = axis_web_action_row_new(request);
	HtmxResponse *response;

	htmx_node_set_text_content(heading, title);
	ADD(content, heading);
	ADD(content, axis_web_storage_text(NULL, plan->label));
	if (plan->release_name != NULL) {
		g_autofree gchar *from = g_strdup_printf("The download that you grabbed: %s", plan->release_name);

		ADD(content, axis_web_storage_text("help", from));
	}
	if (changed)
		ADD(content, axis_web_storage_text("notice notice-warning", "What replacing does changed since this page was drawn, "
			"so nothing was replaced. This is what it does now. Read it again, and confirm if you still want it."));
	if (plan->why != NULL) {
		g_autofree gchar *why = g_strdup_printf("Axis cannot do this now, and nothing is replaced. %s", plan->why);

		ADD(card, axis_web_storage_text("notice notice-warning", why));
		ADD(content, card);
	} else {
		add_outcome(card, plan);
		ADD(content, card);
		card = axis_web_storage_card("Which file replaces which");
		ADD(card, songs_table(plan));
		ADD(content, card);
	}
	axis_web_action_row_link(row, AXIS_WEB_ACTION_PLAIN, back, "Keep the album's files");
	if (plan->why == NULL) {
		HtmxNode *form = axis_web_action_row_post(row, AXIS_WEB_ACTION_DANGER, here, "Replace the album's files");

		ADD(form, axis_web_auth_hidden("confirm", "yes"));
		ADD(form, axis_web_auth_hidden("digest", plan->digest));
	}
	ADD(content, axis_web_action_row_end(row));
	response = axis_web_page_respond(request, title, HTMX_NODE(content));
	if (changed)
		htmx_response_set_status(response, 409);
	return response;
}

static HtmxResponse *
replace_done(
	AxisMusic   *self,
	HtmxRequest *request,
	gpointer     data
){
	ReplaceWork *work = data;
	g_autofree gchar *back = g_strdup_printf("/imports/%" G_GINT64_FORMAT, work->import);

	(void)self;
	if (work->error != NULL) {
		g_autofree gchar *message = NULL;

		if (work->plan != NULL)
			return replace_page(request, work->plan, TRUE);
		/* (The second post of a double click finds it confirmed.) */
		if (g_error_matches(work->error, AXIS_MUSIC_ERROR, AXIS_MUSIC_ERROR_IN_FLIGHT))
			return axis_web_place_redirect(request, back, "replace_files", NULL);
		if (work->error->domain != AXIS_MUSIC_ERROR)
			return axis_web_internal_error(request, work->error);
		message = g_strdup_printf("%c%s%s", g_ascii_toupper(work->error->message[0]), work->error->message + 1,
			g_str_has_suffix(work->error->message, ".") ? "" : ".");
		return axis_web_error_respond(request, work->error->code == AXIS_MUSIC_ERROR_INVALID ? 400 : 409,
			"Nothing was replaced", message);
	}
	if (work->confirm) {
		axis_web_storage_audit(request, "import %" G_GINT64_FORMAT " confirmed to replace its album's files", work->import);
		return axis_web_place_redirect(request, back, "replace_files", NULL);
	}
	if (work->plan == NULL)
		return axis_web_error_respond(request, 404, "Not found", "This import does not offer to replace an album's files.");
	return replace_page(request, work->plan, FALSE);
}

static HtmxResponse *
open_replace(
	HtmxRequest *request,
	GHashTable  *params,
	AxisMusic   *self,
	gboolean     confirm
){
	const gchar *text = params != NULL ? g_hash_table_lookup(params, "id") : NULL;
	const gchar *digest = confirm ? htmx_request_get_form_value(request, "digest") : NULL;
	guint64 id = 0;
	ReplaceWork *work;

	if (text == NULL || strlen(text) > 18 || !g_ascii_string_to_unsigned(text, 10, 1, G_MAXINT64, &id, NULL))
		return axis_web_error_respond(request, 404, "Not found", "There is nothing at this address.");
	if (confirm && (!axis_web_storage_form_yes(request, "confirm") || digest == NULL || strlen(digest) != 64))
		return axis_web_error_respond(request, 400, "Nothing was replaced", "Replacing an album's files is confirmed on the "
			"page that says what it does.");
	work = g_new0(ReplaceWork, 1);
	work->import = (gint64)id;
	work->confirm = confirm;
	work->digest = g_strdup(digest);
	work->user = g_strdup(axis_web_request_get_username(request));
	return axis_music_web_dispatch(self, request, replace_run, replace_done, work, replace_work_free);
}

static HtmxResponse *
handle_page(HtmxRequest *request, GHashTable *params, gpointer user_data)
{
	return open_replace(request, params, user_data, FALSE);
}

static HtmxResponse *
handle_post(HtmxRequest *request, GHashTable *params, gpointer user_data)
{
	return open_replace(request, params, user_data, TRUE);
}

void
axis_music_web_replace_register(
	AxisMusic *self,
	AxisWeb   *web
){
	axis_web_route_full(web, HTMX_METHOD_GET, "/music/replace/:id", AXIS_WEB_ROUTE_ADMIN, handle_page, self);
	axis_web_route_full(web, HTMX_METHOD_POST, "/music/replace/:id", AXIS_WEB_ROUTE_ADMIN, handle_post, self);
}
