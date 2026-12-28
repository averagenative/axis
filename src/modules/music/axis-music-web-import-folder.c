/*
 * axis-music-web-import-folder.c - the Import folder page under Music, and
 * its notices
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * (add-music-module, stage 4's second part, task 6.7.)  For each import
 * folder of Music: its choices (the Music folder it files into, the
 * profile and the switch of an album it adds, whether it adds an album that
 * is not in Axis, and whether it cleans up after filing), and what was put
 * into it: what waits for a person first, each with its question and the
 * answers it offers, then what settles, what is being filed, and what was
 * filed.  One notice for each name that waits (one that counts them above
 * AXIS_ATTENTION_MAX_OF_A_KIND), linking to its row.
 */

#include "modules/music/axis-music-private.h"

#include <string.h>

#include "core/axis-size.h"
#include "library/axis-library-name.h"
#include "web/axis-web-action-row.h"
#include "web/axis-web-attention.h"
#include "web/axis-web-auth-private.h"
#include "web/axis-web-browser-private.h"
#include "web/axis-web-place.h"
#include "web/axis-web-private.h"
#include "web/axis-web-storage-private.h"

#define ADD axis_web_storage_add

/* A count of notices that stays until at most so many wait. */
#define SINGLES_BACK 3

static gint64
number_of(const gchar *text)
{
	guint64 value = 0;

	if (text == NULL || text[0] == '\0' || strlen(text) > 18 ||
	    !g_ascii_string_to_unsigned(text, 10, 1, G_MAXINT64, &value, NULL))
		return 0;
	return (gint64)value;
}

static gint64
row_int(
	AxisDbResult *result,
	guint         row,
	guint         column
){
	gint64 value = 0;

	if (result == NULL || axis_db_result_is_null(result, row, column))
		return 0;
	axis_db_result_get_int64(result, row, column, &value);
	return value;
}

/* ── The page ───────────────────────────────────────────────────── */

typedef struct
{
	GPtrArray    *folders;
	GPtrArray    *dests;		/* AxisMusicFolder */
	AxisDbResult *profiles;
	GError       *error;
} PageWork;

static void
page_work_free(gpointer data)
{
	PageWork *work = data;

	if (work->folders != NULL)
		g_ptr_array_unref(work->folders);
	if (work->dests != NULL)
		g_ptr_array_unref(work->dests);
	g_clear_pointer(&work->profiles, axis_db_result_free);
	g_clear_error(&work->error);
	g_free(work);
}

static void
page_run(
	AxisMusic *self,
	gpointer   data
){
	PageWork *work = data;

	if (!axis_music_import_folders(self, &work->folders, &work->error) ||
	    !axis_music_folders(self, &work->dests, &work->error))
		return;
	(void)axis_db_pool_exec(self->pool, "SELECT id, name FROM music_profile ORDER BY name, id", 0, NULL,
		&work->profiles, &work->error);
}

static HtmxNode *
select_of(
	const gchar  *id,
	const gchar  *label_text,
	const gchar  *name,
	const gchar  *none,
	gint64        chosen,
	const gchar  *help,
	HtmxSelect  **out
){
	HtmxDiv *field = htmx_div_new();
	HtmxLabel *label = htmx_label_new_for(id);
	HtmxSelect *select = htmx_select_new_with_name(name);

	htmx_element_add_class(HTMX_ELEMENT(field), "field");
	htmx_node_set_text_content(HTMX_NODE(label), label_text);
	ADD(field, label);
	htmx_element_set_id(HTMX_ELEMENT(select), id);
	if (none != NULL) {
		HtmxOption *option = htmx_option_new_with_value("0", none);

		if (chosen <= 0)
			htmx_option_set_selected(option, TRUE);
		ADD(select, option);
	}
	ADD(field, select);
	if (help != NULL)
		ADD(field, axis_web_storage_text("help", help));
	*out = select;
	return HTMX_NODE(field);
}

static void
option_of(
	HtmxSelect  *select,
	gint64       value,
	const gchar *text,
	gboolean     selected
){
	g_autofree gchar *v = g_strdup_printf("%" G_GINT64_FORMAT, value);
	HtmxOption *option = htmx_option_new_with_value(v, text);

	if (selected)
		htmx_option_set_selected(option, TRUE);
	ADD(select, option);
}

static HtmxNode *
choices_form(
	HtmxRequest                 *request,
	PageWork                    *work,
	const AxisMusicImportFolder *folder
){
	g_autofree gchar *action = g_strdup_printf(AXIS_MUSIC_IMPORT_FOLDER_PATH "/%" G_GINT64_FORMAT "/choices",
		folder->root_id);
	g_autofree gchar *dest_id = g_strdup_printf("folder-%" G_GINT64_FORMAT "-dest", folder->root_id);
	g_autofree gchar *profile_id = g_strdup_printf("folder-%" G_GINT64_FORMAT "-profile", folder->root_id);
	g_autofree gchar *add_id = g_strdup_printf("folder-%" G_GINT64_FORMAT "-add", folder->root_id);
	g_autofree gchar *cleanup_id = g_strdup_printf("folder-%" G_GINT64_FORMAT "-cleanup", folder->root_id);
	g_autofree gchar *tags_id = g_strdup_printf("folder-%" G_GINT64_FORMAT "-tags", folder->root_id);
	HtmxNode *form = axis_web_auth_post_form(request, action);
	HtmxNode *dest;
	HtmxNode *profile;
	HtmxSelect *select = NULL;
	guint i;

	htmx_element_add_class(HTMX_ELEMENT(form), "form");
	dest = select_of(dest_id, "Music folder for new albums", "dest", "None yet", folder->dest_root_id,
		"When this import folder adds an album to Axis, Axis files it into this Music folder, which must be of the kind "
		"A folder Axis keeps itself. An album that is already in Axis goes into its own Music folder, which the "
		"album's page shows.", &select);
	for (i = 0; work->dests != NULL && i < work->dests->len; i++) {
		const AxisMusicFolder *f = g_ptr_array_index(work->dests, i);

		option_of(select, f->id, f->label, f->id == folder->dest_root_id);
	}
	axis_web_auth_add(form, dest);
	profile = select_of(profile_id, "Format profile for new albums", "profile", "The default profile",
		folder->profile_id, "The profile of an album that this import folder adds. It also decides which formats the "
		"import takes for that album.", &select);
	for (i = 0; work->profiles != NULL && i < axis_db_result_get_n_rows(work->profiles); i++)
		option_of(select, row_int(work->profiles, i, 0), axis_db_result_get_text(work->profiles, i, 1),
			row_int(work->profiles, i, 0) == folder->profile_id);
	axis_web_auth_add(form, profile);
	axis_web_auth_add(form, axis_web_storage_checkbox_full(add_id, "Add albums that are not in Axis yet", "add_albums",
		FALSE, folder->add_albums));
	axis_web_auth_add(form, axis_web_storage_text("help", "When this is off, an album that Axis recognizes but does "
		"not have waits here until you select Add the album and file it. When it is on, Axis adds the album to Music "
		"with Get this album off, so it does not look for the songs the album lacks, and files the songs put here."));
	axis_web_auth_add(form, axis_web_storage_checkbox_full(cleanup_id, "Clean up after filing", "cleanup", FALSE,
		folder->cleanup));
	axis_web_auth_add(form, axis_web_storage_text("help", "When an album is filed and no audio file is left in its "
		"folder here, Axis moves the small files that go with an album to the recycle folder of the disk "
		"(.axis-recycle at its top) and removes the folders left empty. The small files are images, .nfo, .log, .cue, "
		".m3u, .sfv, .md5, .ffp, .accurip, .url, .nzb and .torrent files, .txt files of 64 KiB at most, Thumbs.db, "
		".DS_Store, desktop.ini and a Mac's ._ files, each 20 MiB at most. Any other file stays, and so does its "
		"folder. When an audio file is left, such as a song the album already has or a file that is not a track of "
		"it, Axis cleans up nothing in that folder."));
	/* (Task 6.7: off by default, whatever "Write tags at import" says.) */
	axis_web_auth_add(form, axis_web_storage_checkbox_full(tags_id, "Tag what this folder brings in", "tags", FALSE,
		folder->tags));
	axis_web_auth_add(form, axis_web_storage_text("help", "Axis writes the album's facts from MusicBrainz into the "
		"tags of each file it files from this folder. Off: the files' tags stay as they are."));
	axis_web_auth_add(form, axis_web_auth_button("Save the choices", axis_web_action_class(AXIS_WEB_ACTION_MAIN)));
	return form;
}

static const gchar *
how_label(const gchar *how)
{
	return g_strcmp0(how, "beside") == 0 ? "File these songs beside them" : g_strcmp0(how, "own") == 0 ?
		"File the album in its own folder" : "File these songs";
}

static const gchar *
state_words(const AxisMusicDrop *drop)
{
	if (g_strcmp0(drop->state, "settling") == 0)
		return drop->is_folder ? "Settling. Axis takes this folder once it stops changing." :
			"Settling. Axis takes this file once it stops changing.";
	if (g_strcmp0(drop->state, "importing") == 0 && g_strcmp0(drop->import_state, "waiting") == 0)
		return "Waits to be filed. Its import waits for its turn, or for the disk, and then Axis files these files.";
	if (g_strcmp0(drop->state, "importing") == 0)
		return "Being filed. Axis is filing these files now.";
	if (g_strcmp0(drop->state, "filed") == 0)
		return "Filed.";
	if (g_strcmp0(drop->state, "left") == 0)
		return "Left there. Axis does not file it or ask about it until it changes.";
	return "Waits for you.";
}

static HtmxNode *
drop_card(
	HtmxRequest         *request,
	const AxisMusicDrop *drop
){
	g_autofree gchar *card_id = g_strdup_printf("drop-%" G_GINT64_FORMAT, drop->id);
	g_autofree gchar *action = g_strdup_printf(AXIS_MUSIC_IMPORT_FOLDER_PATH "/drops/%" G_GINT64_FORMAT,
		drop->id);
	g_autofree gchar *size = axis_size_format(drop->size);
	g_autofree gchar *what = drop->is_folder ? g_strdup_printf("This folder holds %u file%s, %u of them audio, %s in "
		"all.", drop->files, drop->files == 1 ? "" : "s", drop->songs, size) :
		g_strdup_printf("This file is %s.", size);
	HtmxNode *card = axis_web_storage_card(drop->shown);
	gboolean waiting = g_strcmp0(drop->state, "waiting") == 0;
	AxisWebActionRow *row;
	guint i;

	htmx_element_set_id(HTMX_ELEMENT(card), card_id);
	ADD(card, axis_web_storage_text("help", what));
	ADD(card, axis_web_storage_text(waiting ? "notice notice-warning" : NULL, state_words(drop)));
	if (drop->title_label != NULL && g_strcmp0(drop->code, "asked") != 0) {
		g_autofree gchar *is = g_strdup_printf("Recognized as %s.", drop->title_label);

		ADD(card, axis_web_storage_text(NULL, is));
	}
	if (drop->reason != NULL)
		ADD(card, axis_web_storage_text(NULL, drop->reason));
	if (drop->album_id > 0) {
		g_autofree gchar *href = g_strdup_printf("/music/albums/%" G_GINT64_FORMAT, drop->album_id);
		HtmxP *line = htmx_p_new();

		ADD(line, axis_web_browser_link(href, "Open the album"));
		ADD(card, line);
	}
	if (!waiting && g_strcmp0(drop->state, "left") != 0)
		return card;
	if (!axis_web_request_is_admin(request))
		return card;
	row = axis_web_action_row_new(request);
	if (g_strcmp0(drop->code, "asked") == 0) {
		for (i = 0; i < drop->candidates->len; i++) {
			g_autofree gchar *title = g_strdup_printf("%" G_GINT64_FORMAT, g_array_index(drop->candidates, gint64,
				i));
			g_autofree gchar *label = g_strdup_printf("It is %s", (const gchar *)g_ptr_array_index(
				drop->candidate_labels, i));
			/* (The only candidate drawn as the answer; of several, which
			 * Axis could not tell apart, none.) */
			HtmxNode *form = axis_web_action_row_post(row, drop->candidates->len == 1 ? AXIS_WEB_ACTION_MAIN :
				AXIS_WEB_ACTION_PLAIN, action, label);

			axis_web_auth_add(form, axis_web_auth_hidden("act", "answer"));
			axis_web_auth_add(form, axis_web_auth_hidden("title", title));
		}
	} else if (g_strcmp0(drop->code, "not_in_axis") == 0) {
		HtmxNode *form = axis_web_action_row_post(row, AXIS_WEB_ACTION_MAIN, action, "Add the album and file it");

		axis_web_auth_add(form, axis_web_auth_hidden("act", "add"));
	} else if (g_strcmp0(drop->code, "held") == 0 && drop->question != NULL) {
		const gchar *first = NULL;
		const gchar *second = NULL;
		const gchar *hows[2];

		axis_music_hold_hows(drop->import_reason, &first, &second);
		hows[0] = first;
		hows[1] = second;
		for (i = 0; i < 2; i++) {
			HtmxNode *form;

			if (i > 0 && hows[i] == NULL)
				continue;
			form = axis_web_action_row_post(row, i == 0 ? AXIS_WEB_ACTION_MAIN : AXIS_WEB_ACTION_PLAIN, action,
				how_label(hows[i]));
			axis_web_auth_add(form, axis_web_auth_hidden("act", "file"));
			axis_web_auth_add(form, axis_web_auth_hidden("question", drop->question));
			if (hows[i] != NULL)
				axis_web_auth_add(form, axis_web_auth_hidden("how", hows[i]));
		}
	}
	/* (Not where looking again changes nothing: what it brings Axis has.) */
	if (g_strcmp0(drop->code, "asked") != 0 && g_strcmp0(drop->code, "not_in_axis") != 0 &&
	    g_strcmp0(drop->code, "held") != 0 && g_strcmp0(drop->code, "nothing_new") != 0) {
		HtmxNode *form = axis_web_action_row_post(row, AXIS_WEB_ACTION_PLAIN, action, "Look again");

		axis_web_auth_add(form, axis_web_auth_hidden("act", "again"));
	}
	if (waiting) {
		HtmxNode *form = axis_web_action_row_post(row, AXIS_WEB_ACTION_PLAIN, action, "Leave it there");

		axis_web_auth_add(form, axis_web_auth_hidden("act", "leave"));
	}
	ADD(card, axis_web_action_row_end(row));
	return card;
}

static HtmxNode *
page_notice(HtmxRequest *request)
{
	const gchar *done = htmx_request_get_query_param(request, "done");
	const gchar *text = NULL;

	if (g_strcmp0(done, "saved") == 0)
		text = "Saved. These choices apply to what Axis files from this import folder from now on.";
	else if (g_strcmp0(done, "answered") == 0)
		text = "Saved. Axis applies your answer within a minute. Its card then says what became of it.";
	else if (g_strcmp0(done, "left") == 0)
		text = "Left there. Axis does not file it or ask about it until it changes.";
	return text != NULL ? axis_web_storage_text("notice notice-ok", text) : NULL;
}

static HtmxResponse *
page_done(
	AxisMusic   *self,
	HtmxRequest *request,
	gpointer     data
){
	PageWork *work = data;
	g_autoptr(HtmxDiv) content = htmx_div_new();
	HtmxHeading *h1 = htmx_h1_new();
	HtmxNode *notice;
	guint i;

	(void)self;
	if (work->error != NULL)
		return axis_web_internal_error(request, work->error);
	htmx_node_set_text_content(HTMX_NODE(h1), "Import folder");
	ADD(content, h1);
	ADD(content, axis_web_page_intro("Put album folders into an import folder of Music, and Axis files each album it "
		"recognizes into your library as it files a download, with the same checks, the same names, and the same "
		"question before it puts songs into a folder of yours. Anything Axis is not sure of waits here for you."));
	notice = page_notice(request);
	if (notice != NULL)
		ADD(content, notice);
	if (work->folders->len == 0) {
		HtmxP *line = htmx_p_new();

		ADD(line, axis_web_storage_text(NULL, "Music has no import folder yet. Add one under Storage, with What it "
			"holds set to Music and Kind of folder set to An import folder."));
		ADD(content, line);
		ADD(content, axis_web_browser_link("/storage/roots", "Open Library folders"));
	}
	for (i = 0; i < work->folders->len; i++) {
		const AxisMusicImportFolder *folder = g_ptr_array_index(work->folders, i);
		g_autofree gchar *folder_id = g_strdup_printf("folder-%" G_GINT64_FORMAT, folder->root_id);
		HtmxNode *card = axis_web_storage_card(folder->name);
		HtmxHeading *h2 = htmx_h2_new();
		guint k;

		htmx_element_set_id(HTMX_ELEMENT(card), folder_id);
		if (folder->dest_root_id <= 0)
			ADD(card, axis_web_storage_text("notice notice-warning", "Choose a Music folder for new albums. Until "
				"then, Axis files only albums that are already in Axis."));
		ADD(card, choices_form(request, work, folder));
		ADD(content, card);
		htmx_node_set_text_content(HTMX_NODE(h2), "What is in this import folder");
		ADD(content, h2);
		if (folder->drops->len == 0)
			ADD(content, axis_web_storage_text("no-results", "Nothing is in this import folder now."));
		for (k = 0; k < folder->drops->len; k++)
			ADD(content, drop_card(request, g_ptr_array_index(folder->drops, k)));
		if (folder->total > folder->drops->len) {
			g_autofree gchar *more = g_strdup_printf("This page shows %u of the %u names in this import folder, those "
				"that wait for you first. The others are listed once some of these are filed, left there or taken "
				"out.", folder->drops->len, folder->total);

			ADD(content, axis_web_storage_text("help", more));
		}
	}
	return axis_web_page_respond(request, "Import folder", HTMX_NODE(content));
}

static HtmxResponse *
handle_page(HtmxRequest *request, GHashTable *params, gpointer user_data)
{
	(void)params;
	return axis_music_web_dispatch(user_data, request, page_run, page_done, g_new0(PageWork, 1), page_work_free);
}

/* ── Answers and choices ────────────────────────────────────────── */

typedef struct
{
	gboolean                      choices;
	gint64                        id;
	AxisMusicImportFolderChoices  values;
	AxisMusicDropAction           action;
	gint64                        title_id;
	gchar                        *how;
	gchar                        *question;
	gchar                        *user;
	GError                       *error;
} ActWork;

static void
act_work_free(gpointer data)
{
	ActWork *work = data;

	g_free(work->how);
	g_free(work->question);
	g_free(work->user);
	g_clear_error(&work->error);
	g_free(work);
}

static void
act_run(
	AxisMusic *self,
	gpointer   data
){
	ActWork *work = data;

	if (work->choices)
		(void)axis_music_import_folder_save(self, work->id, &work->values, work->user, &work->error);
	else
		(void)axis_music_drop_act(self, work->id, work->action, work->title_id, work->how, work->question, work->user,
			&work->error);
}

static HtmxResponse *
act_done(
	AxisMusic   *self,
	HtmxRequest *request,
	gpointer     data
){
	ActWork *work = data;
	g_autofree gchar *place = NULL;

	(void)self;
	if (work->error != NULL) {
		g_autofree gchar *message = NULL;
		guint status;

		if (work->error->domain != AXIS_MUSIC_ERROR)
			return axis_web_internal_error(request, work->error);
		message = g_strdup_printf("%c%s.", g_ascii_toupper(work->error->message[0]), work->error->message + 1);
		status = work->error->code == AXIS_MUSIC_ERROR_NOT_FOUND ? 404 :
			work->error->code == AXIS_MUSIC_ERROR_INVALID ? 400 : 409;
		return axis_web_error_respond(request, status, "Not saved", message);
	}
	if (work->choices) {
		place = g_strdup_printf("folder-%" G_GINT64_FORMAT, work->id);
		axis_web_storage_audit(request, "music import folder %" G_GINT64_FORMAT ": choices saved", work->id);
		return axis_web_place_redirect(request, AXIS_MUSIC_IMPORT_FOLDER_PATH, "saved", place);
	}
	place = g_strdup_printf("drop-%" G_GINT64_FORMAT, work->id);
	axis_web_storage_audit(request, "music import folder: drop %" G_GINT64_FORMAT " answered", work->id);
	return axis_web_place_redirect(request, AXIS_MUSIC_IMPORT_FOLDER_PATH, work->action == AXIS_MUSIC_DROP_LEAVE ?
		"left" : "answered", place);
}

static HtmxResponse *
handle_choices(HtmxRequest *request, GHashTable *params, gpointer user_data)
{
	gint64 id = number_of(params != NULL ? g_hash_table_lookup(params, "id") : NULL);
	const gchar *dest = htmx_request_get_form_value(request, "dest");
	const gchar *profile = htmx_request_get_form_value(request, "profile");
	ActWork *work;

	if (id <= 0)
		return axis_web_error_respond(request, 404, "Not found", "There is nothing at this address.");
	work = g_new0(ActWork, 1);
	work->choices = TRUE;
	work->id = id;
	work->values.dest_root_id = number_of(dest);
	work->values.profile_id = number_of(profile);
	work->values.add_albums = htmx_request_get_form_value(request, "add_albums") != NULL;
	work->values.cleanup = htmx_request_get_form_value(request, "cleanup") != NULL;
	work->values.tags = htmx_request_get_form_value(request, "tags") != NULL;
	work->user = g_strdup(axis_web_request_get_username(request));
	return axis_music_web_dispatch(user_data, request, act_run, act_done, work, act_work_free);
}

static HtmxResponse *
handle_drop(HtmxRequest *request, GHashTable *params, gpointer user_data)
{
	gint64 id = number_of(params != NULL ? g_hash_table_lookup(params, "id") : NULL);
	const gchar *act = htmx_request_get_form_value(request, "act");
	const gchar *how = htmx_request_get_form_value(request, "how");
	const gchar *question = htmx_request_get_form_value(request, "question");
	ActWork *work;
	AxisMusicDropAction action;

	if (id <= 0)
		return axis_web_error_respond(request, 404, "Not found", "There is nothing at this address.");
	if (g_strcmp0(act, "answer") == 0)
		action = AXIS_MUSIC_DROP_ANSWER;
	else if (g_strcmp0(act, "add") == 0)
		action = AXIS_MUSIC_DROP_ADD;
	else if (g_strcmp0(act, "file") == 0)
		action = AXIS_MUSIC_DROP_FILE;
	else if (g_strcmp0(act, "again") == 0)
		action = AXIS_MUSIC_DROP_AGAIN;
	else if (g_strcmp0(act, "leave") == 0)
		action = AXIS_MUSIC_DROP_LEAVE;
	else
		return axis_web_error_respond(request, 400, "Not saved", "Choose one of the answers the page offers.");
	if ((how != NULL && strlen(how) > 16) || (question != NULL && strlen(question) > 64))
		return axis_web_error_respond(request, 400, "Not saved", "Choose one of the answers the page offers.");
	work = g_new0(ActWork, 1);
	work->id = id;
	work->action = action;
	work->title_id = number_of(htmx_request_get_form_value(request, "title"));
	work->how = how != NULL && how[0] != '\0' ? g_strdup(how) : NULL;
	work->question = g_strdup(question);
	work->user = g_strdup(axis_web_request_get_username(request));
	return axis_music_web_dispatch(user_data, request, act_run, act_done, work, act_work_free);
}

/* ── The notices ────────────────────────────────────────────────── */

/* One for each name that waits for a person, linking to its row; above
 * AXIS_ATTENTION_MAX_OF_A_KIND, one that counts them, which stays until at
 * most SINGLES_BACK wait. */
static gboolean
drops_source(
	const AxisAttentionReading  *reading,
	GPtrArray                   *items,
	gpointer                     user_data,
	GError                     **error
){
	AxisMusic *self = user_data;
	g_autoptr(AxisDbResult) result = NULL;
	gboolean counted;
	gint64 total = 0;
	guint n;
	guint i;

	if (self->pool == NULL)
		return TRUE;
	if (!axis_db_pool_query_bounded(self->pool, "SELECT d.id, d.name, r.name, count(*) OVER (), d.is_folder FROM music_drop d"
	        " JOIN library_root r ON r.id = d.root_id WHERE d.state = 'waiting' AND r.media_type = 'music'"
	        " AND r.mode = 'import' ORDER BY d.id DESC LIMIT 6", reading->deadline_ms, &result, error))
		return FALSE;
	n = axis_db_result_get_n_rows(result);
	if (n > 0)
		axis_db_result_get_int64(result, 0, 3, &total);
	counted = total > AXIS_ATTENTION_MAX_OF_A_KIND || (g_atomic_int_get(&self->drops_counted) &&
		total > SINGLES_BACK);
	g_atomic_int_set(&self->drops_counted, counted ? 1 : 0);
	if (n == 0)
		return TRUE;
	if (counted) {
		g_autofree gchar *text = g_strdup_printf("%" G_GINT64_FORMAT " folders and files put into an import folder of "
			"Music wait for you. Axis has not filed them, and the Import folder page says why for each.", total);
		AxisAttentionItem *item;

		item = axis_attention_item_new("music.import_folder", "", AXIS_ATTENTION_WAITING, (guint64)total,
			row_int(result, 0, 0));
		axis_attention_item_say(item, text, NULL, NULL);
		axis_attention_item_link(item, AXIS_MUSIC_IMPORT_FOLDER_PATH, "Open the Import folder page");
		g_ptr_array_add(items, item);
		return TRUE;
	}
	for (i = 0; i < n; i++) {
		const gchar *id = axis_db_result_get_text(result, i, 0);
		g_autofree gchar *href = g_strdup_printf(AXIS_MUSIC_IMPORT_FOLDER_PATH "#drop-%s", id);
		g_autofree gchar *name = axis_library_name_display(axis_db_result_get_text(result, i, 1));
		g_autofree gchar *after = g_strdup_printf(" in the import folder %s waits for you. Axis has not filed it.",
			axis_db_result_get_text(result, i, 2));
		AxisAttentionItem *item;

		item = axis_attention_item_new("music.import_folder", id, AXIS_ATTENTION_WAITING, 1, row_int(result, i, 0));
		axis_attention_item_say(item, g_strcmp0(axis_db_result_get_text(result, i, 4), "t") == 0 ? "The folder " :
			"The file ", name, after);
		axis_attention_item_link(item, href, "Answer on the Import folder page");
		g_ptr_array_add(items, item);
	}
	return TRUE;
}

void
axis_music_web_import_folder_register(
	AxisMusic *self,
	AxisWeb   *web
){
	axis_web_add_attention_source(web, "the music put into the import folders", drops_source, self);
	axis_web_route_full(web, HTMX_METHOD_GET, AXIS_MUSIC_IMPORT_FOLDER_PATH, AXIS_WEB_ROUTE_ADMIN, handle_page, self);
	axis_web_route_full(web, HTMX_METHOD_POST, AXIS_MUSIC_IMPORT_FOLDER_PATH "/:id/choices", AXIS_WEB_ROUTE_ADMIN,
		handle_choices, self);
	axis_web_route_full(web, HTMX_METHOD_POST, AXIS_MUSIC_IMPORT_FOLDER_PATH "/drops/:id", AXIS_WEB_ROUTE_ADMIN,
		handle_drop, self);
}
