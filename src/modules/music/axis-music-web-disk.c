/*
 * axis-music-web-disk.c - Music on disk and Missing songs
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * (add-music-module, stage 4.)
 *
 *   GET  /music/on-disk                 what recognition found in the Music
 *                                       folders: how far it is, and the
 *                                       folders by state (show=asked, sure,
 *                                       not_recognized, pending, songs;
 *                                       unit=<id> for one) (administrators)
 *   POST /music/on-disk/:id/answer      a person's answer to a folder that
 *                                       waits (title=<album's title id>, or 0
 *                                       for "It is none of these")
 *   POST /music/on-disk/:id/search      "Search for its album" (artist=,
 *                                       album=)
 *   GET  /music/missing                 the albums that lack a few songs
 *                                       (most=1, 2, 3, 5 or any; page=)
 *   POST /music/missing/get             "Get the missing songs" of the ticked
 *                                       albums (album-<id>=yes): the
 *                                       confirmation, then with confirm=yes
 *                                       their switches on (administrators)
 *
 * No page asks MusicBrainz anything or reads a file: an answer and a search
 * are written for the recognition job (axis-music-identify.c), which acts
 * on them in its next run.  Every action is an administrator's.
 */

#include "modules/music/axis-music-private.h"

#include <string.h>

#include "web/axis-web-action-row.h"
#include "web/axis-web-attention.h"
#include "web/axis-web-auth-private.h"
#include "web/axis-web-browser-private.h"
#include "web/axis-web-place.h"
#include "web/axis-web-private.h"
#include "web/axis-web-storage-private.h"
#include "web/axis-web-table.h"
#include "web/axis-web-titles.h"

#define ADD axis_web_storage_add

/* Folders, and albums, on a page. */
#define DISK_PAGE     40
#define MISSING_PAGE  100
/* The most albums one "Get the missing songs" takes. */
#define MAX_TICKED    500
/* The longest artist or album a search takes. */
#define MAX_SEARCH    AXIS_META_MUSIC_QUERY_MAX_BYTES

/* ── Small pieces ───────────────────────────────────────────────── */

static HtmxNode *
heading(
	guint        level,
	const gchar *text
){
	HtmxNode *node = level == 1 ? HTMX_NODE(htmx_h1_new()) : HTMX_NODE(htmx_h2_new());

	htmx_node_set_text_content(node, text);
	return node;
}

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
param_id(GHashTable *params)
{
	return number_of(params != NULL ? g_hash_table_lookup(params, "id") : NULL);
}

static HtmxNode *
line_with_link(
	const gchar *before,
	const gchar *href,
	const gchar *label,
	const gchar *after
){
	HtmxP *line = htmx_p_new();

	if (before != NULL) {
		HtmxSpan *span = htmx_span_new();

		htmx_node_set_text_content(HTMX_NODE(span), before);
		ADD(line, span);
	}
	ADD(line, axis_web_browser_link(href, label));
	if (after != NULL) {
		HtmxSpan *span = htmx_span_new();

		htmx_node_set_text_content(HTMX_NODE(span), after);
		ADD(line, span);
	}
	return HTMX_NODE(line);
}

/* "A, B and 3 more", at most @most named. */
static gchar *
names_of_list(
	GPtrArray *names,
	guint      most
){
	GString *out = g_string_new(NULL);
	guint shown = MIN(names->len, most);
	guint i;

	for (i = 0; i < shown; i++) {
		if (i > 0)
			g_string_append(out, i + 1 == names->len ? " and " : ", ");
		g_string_append(out, g_ptr_array_index(names, i));
	}
	if (names->len > shown)
		g_string_append_printf(out, " and %u more", names->len - shown);
	return g_string_free(out, FALSE);
}

/* A message of an error of the module, as a sentence. */
static gchar *
sentence_of(const GError *error)
{
	return g_strdup_printf("%c%s.", g_ascii_toupper(error->message[0]), error->message + 1);
}

/* ── Music on disk ──────────────────────────────────────────────── */

static const struct
{
	const gchar *show;
	const gchar *label;
	const gchar *none;
} shows[] = {
	{ "asked", "Waiting for you", "No folder waits for you." },
	{ "sure", "Recognized", "Axis has not recognized a folder yet." },
	{ "not_recognized", "Not recognized", "Axis has recognized every folder it checked, or asked you about it." },
	{ "pending", "Not checked yet", "Axis has checked every folder." },
	{ "songs", "Loose songs", "No loose songs were found." },
};

typedef struct
{
	gchar                 *show;
	gint64                 unit_id;
	guint                  page;
	AxisMusicDiskProgress  progress;
	GPtrArray             *units;	/* AxisMusicDiskUnit */
	gint64                 total;
	GError                *error;
} DiskWork;

static void
disk_work_free(gpointer data)
{
	DiskWork *work = data;

	g_free(work->show);
	g_clear_pointer(&work->units, g_ptr_array_unref);
	g_clear_error(&work->error);
	g_free(work);
}

static void
disk_run(
	AxisMusic *self,
	gpointer   data
){
	DiskWork *work = data;
	if (!axis_music_disk_progress(self, &work->progress, &work->error))
		return;
	(void)axis_music_disk_list(self, work->show, work->unit_id, (work->page - 1) * DISK_PAGE, DISK_PAGE, &work->units,
		&work->total, &work->error);
}

static HtmxNode *
progress_card(const AxisMusicDiskProgress *p)
{
	HtmxNode *card = axis_web_storage_card("Progress");
	g_autofree gchar *text = NULL;

	htmx_element_set_id(HTMX_ELEMENT(card), "progress");
	if (p->roots == 0) {
		ADD(card, axis_web_storage_text(NULL, "Music has no library folder of the mode A folder Axis keeps itself. "
			"Axis checks the music in such a folder once you add one under Storage and it is scanned."));
		return card;
	}
	text = g_strdup_printf("Axis has checked %" G_GINT64_FORMAT " of %" G_GINT64_FORMAT " album %s: %" G_GINT64_FORMAT
		" recognized, %" G_GINT64_FORMAT " %s for you, %" G_GINT64_FORMAT " not recognized.", p->looked, p->albums,
		p->albums == 1 ? "folder" : "folders", p->sure, p->asked, p->asked == 1 ? "waits" : "wait", p->not_recognized);
	ADD(card, axis_web_storage_text(NULL, text));
	if (p->songs > 0) {
		g_autofree gchar *songs = g_strdup_printf("%" G_GINT64_FORMAT " loose %s in %" G_GINT64_FORMAT " %s %s not in "
			"an album folder. Axis leaves %s alone.", p->song_files, p->song_files == 1 ? "song" : "songs", p->songs,
			p->songs == 1 ? "folder" : "folders", p->song_files == 1 ? "is" : "are", p->song_files == 1 ? "it" :
			"them");

		ADD(card, axis_web_storage_text(NULL, songs));
	}
	if (p->unscanned > 0)
		ADD(card, axis_web_storage_text("help", "A library folder for Music has not been scanned completely yet. Axis "
			"checks its folders after the first complete scan."));
	ADD(card, axis_web_storage_text("help", "Axis only reads tags and folder names here. It changes nothing on disk. "
		"When it is sure of an album, it adds the album to Music with Get this album off, so nothing is searched for "
		"or downloaded until you turn that on. It looks albums up at MusicBrainz's pace, so a large collection takes "
		"hours or days."));
	return card;
}

static HtmxNode *
show_nav(const gchar *show)
{
	HtmxNav *nav = htmx_nav_new();
	HtmxUl *list = htmx_ul_new();
	guint i;

	htmx_element_add_class(HTMX_ELEMENT(nav), "tabs");
	htmx_element_set_attribute(HTMX_ELEMENT(nav), "aria-label", "Folders by state");
	for (i = 0; i < G_N_ELEMENTS(shows); i++) {
		HtmxLi *item = htmx_li_new();
		g_autofree gchar *href = g_strdup_printf("/music/on-disk?show=%s", shows[i].show);

		if (g_strcmp0(show, shows[i].show) == 0) {
			HtmxSpan *here = htmx_span_new();

			htmx_element_set_attribute(HTMX_ELEMENT(here), "aria-current", "page");
			htmx_node_set_text_content(HTMX_NODE(here), shows[i].label);
			ADD(item, here);
		} else {
			ADD(item, axis_web_browser_link(href, shows[i].label));
		}
		ADD(list, item);
	}
	ADD(nav, list);
	return HTMX_NODE(nav);
}

static HtmxNode *
search_form(
	HtmxRequest              *request,
	const AxisMusicDiskUnit  *unit,
	gboolean                  main
){
	g_autofree gchar *action = g_strdup_printf("/music/on-disk/%" G_GINT64_FORMAT "/search", unit->id);
	g_autofree gchar *artist_id = g_strdup_printf("disk-%" G_GINT64_FORMAT "-artist", unit->id);
	g_autofree gchar *album_id = g_strdup_printf("disk-%" G_GINT64_FORMAT "-album", unit->id);
	const gchar *artist = unit->read_artist != NULL ? unit->read_artist : unit->name_artist;
	const gchar *album = unit->read_album != NULL ? unit->read_album : unit->name_album;
	HtmxNode *form = axis_web_auth_post_form(request, action);

	ADD(form, axis_web_storage_text_field(artist_id, "Artist", "artist", artist != NULL ? artist : "", NULL, NULL));
	ADD(form, axis_web_storage_text_field(album_id, "Album", "album", album != NULL ? album : "", NULL,
		"Axis looks the album up at MusicBrainz on its next pass, ahead of the other folders, and compares what it "
		"finds with this folder's files. If nothing fits clearly, it asks you again."));
	ADD(form, axis_web_auth_button("Search for the album", main ? axis_web_action_class(AXIS_WEB_ACTION_MAIN) :
		axis_web_action_class(AXIS_WEB_ACTION_PLAIN)));
	return HTMX_NODE(form);
}

static HtmxNode *
unit_card(
	HtmxRequest              *request,
	const AxisMusicDiskUnit  *unit
){
	HtmxNode *card = axis_web_storage_card(unit->shown != NULL ? unit->shown : "A folder");
	g_autofree gchar *id = g_strdup_printf("unit-%" G_GINT64_FORMAT, unit->id);
	g_autofree gchar *where = g_strdup_printf("%d audio %s in the library folder %s.", unit->files, unit->files == 1 ?
		"file" : "files", unit->root_name != NULL ? unit->root_name : "of Music");

	htmx_element_set_id(HTMX_ELEMENT(card), id);
	ADD(card, axis_web_storage_text(NULL, where));
	if (g_strcmp0(unit->state, "pending") == 0) {
		if (unit->problem != NULL && unit->waits)
			ADD(card, axis_web_storage_text("notice", unit->problem));
		else
			ADD(card, axis_web_storage_text(NULL, unit->person ? "Axis checks this folder again on its next pass, "
				"as you asked." : "Axis has not checked this folder yet."));
		return card;
	}
	/* Recognized: the album first, then what Axis found, as information. */
	if (g_strcmp0(unit->state, "sure") == 0) {
		if (unit->album_id > 0) {
			g_autofree gchar *href = g_strdup_printf("/music/albums/%" G_GINT64_FORMAT, unit->album_id);

			ADD(card, line_with_link("Recognized as ", href, unit->album_label != NULL ? unit->album_label :
				"its album", g_strcmp0(unit->code, "person") == 0 || (g_strcmp0(unit->code, "second_copy") == 0 &&
				unit->decided_by != NULL) ? ", as you said." : "."));
		}
		if (unit->reason != NULL)
			ADD(card, axis_web_storage_text("help", unit->reason));
		return card;
	}
	if (unit->reason != NULL)
		ADD(card, axis_web_storage_text(NULL, unit->reason));
	if (g_strcmp0(unit->state, "asked") == 0) {
		AxisWebActionRow *row = axis_web_action_row_new(request);
		g_autofree gchar *action = g_strdup_printf("/music/on-disk/%" G_GINT64_FORMAT "/answer", unit->id);
		HtmxNode *form;
		guint i;

		/* One album asked about: the reason names it, and the answer is
		 * yes or no.  Several: each listed, and one button each. */
		if (unit->candidates != NULL && unit->candidates->len == 1) {
			const AxisMusicDiskCandidate *c = g_ptr_array_index(unit->candidates, 0);
			g_autofree gchar *value = g_strdup_printf("%" G_GINT64_FORMAT, c->title_id);

			form = axis_web_action_row_post(row, AXIS_WEB_ACTION_MAIN, action, "Yes, it is this album");
			ADD(form, axis_web_auth_hidden("title", value));
			form = axis_web_action_row_post(row, AXIS_WEB_ACTION_PLAIN, action, "No, it is another album");
			ADD(form, axis_web_auth_hidden("title", "0"));
		} else {
			if (unit->candidates != NULL && unit->candidates->len > 0) {
				HtmxUl *list = htmx_ul_new();

				for (i = 0; i < unit->candidates->len; i++) {
					const AxisMusicDiskCandidate *c = g_ptr_array_index(unit->candidates, i);
					g_autofree gchar *text = c->note != NULL ? g_strdup_printf("%s: %s", c->label, c->note) :
						g_strdup(c->label);

					ADD(list, htmx_li_new_with_text(text));
				}
				ADD(card, list);
			}
			for (i = 0; unit->candidates != NULL && i < unit->candidates->len; i++) {
				const AxisMusicDiskCandidate *c = g_ptr_array_index(unit->candidates, i);
				g_autofree gchar *label = g_strdup_printf("It is %s", c->label);
				g_autofree gchar *value = g_strdup_printf("%" G_GINT64_FORMAT, c->title_id);

				form = axis_web_action_row_post(row, AXIS_WEB_ACTION_PLAIN, action, label);
				ADD(form, axis_web_auth_hidden("title", value));
			}
			form = axis_web_action_row_post(row, AXIS_WEB_ACTION_PLAIN, action, "None of these");
			ADD(form, axis_web_auth_hidden("title", "0"));
		}
		ADD(card, axis_web_action_row_end(row));
		ADD(card, axis_web_storage_text("help", "Axis applies your answer on its next pass, usually within a minute: it "
			"adds the album to Music with this folder's files as its songs. Nothing on disk changes either way."));
		ADD(card, axis_web_storage_text(NULL, "If it is another album, search for it:"));
		ADD(card, search_form(request, unit, FALSE));
		return card;
	}
	/* Not recognized: an album folder may be searched for. */
	if (g_strcmp0(unit->kind, "album") == 0 && g_strcmp0(unit->code, "too_many") != 0)
		ADD(card, search_form(request, unit, TRUE));
	return card;
}

static gchar *
disk_page_href(
	guint    page,
	gpointer data
){
	return g_strdup_printf("/music/on-disk?show=%s&page=%u", (const gchar *)data, page);
}

static HtmxNode *
disk_notice(HtmxRequest *request)
{
	const gchar *done = htmx_request_get_query_param(request, "done");
	const gchar *text = NULL;

	if (g_strcmp0(done, "answered") == 0)
		text = "Saved. Axis applies your answer on its next pass. This folder's card then says what became of it.";
	else if (g_strcmp0(done, "none") == 0)
		text = "Saved. Axis lists this folder as not recognized and leaves it alone. To name the album, search for it.";
	else if (g_strcmp0(done, "searching") == 0)
		text = "Axis looks the album up at MusicBrainz on its next pass, ahead of the other folders.";
	return text != NULL ? axis_web_storage_text("notice notice-ok", text) : NULL;
}

static HtmxResponse *
disk_done(
	AxisMusic   *self,
	HtmxRequest *request,
	gpointer     data
){
	DiskWork *work = data;
	g_autoptr(HtmxDiv) content = htmx_div_new();
	HtmxNode *notice;
	const gchar *none = NULL;
	guint i;

	(void)self;
	if (work->error != NULL)
		return axis_web_internal_error(request, work->error);
	ADD(content, heading(1, "Music on disk"));
	ADD(content, axis_web_page_intro("The album folders Axis found in your Music library folders: the ones it "
		"recognized, the ones it is not sure of, and the ones it could not recognize."));
	notice = disk_notice(request);
	if (notice != NULL)
		ADD(content, notice);
	ADD(content, progress_card(&work->progress));
	if (work->unit_id > 0) {
		if (work->units == NULL || work->units->len == 0)
			return axis_web_error_respond(request, 404, "Not found", "Music on disk has no such folder. A scan may "
				"have found that it is gone.");
		ADD(content, line_with_link(NULL, "/music/on-disk?show=asked", "Every folder that waits for you", NULL));
		ADD(content, unit_card(request, g_ptr_array_index(work->units, 0)));
		return axis_web_page_respond(request, "Music on disk", HTMX_NODE(content));
	}
	ADD(content, show_nav(work->show));
	for (i = 0; i < G_N_ELEMENTS(shows); i++) {
		if (g_strcmp0(shows[i].show, work->show) == 0)
			none = shows[i].none;
	}
	if (work->units->len == 0)
		ADD(content, axis_web_storage_text("no-results", none != NULL ? none : "Nothing here."));
	for (i = 0; i < work->units->len; i++)
		ADD(content, unit_card(request, g_ptr_array_index(work->units, i)));
	if (work->total > DISK_PAGE) {
		guint pages = (guint)MIN((work->total + DISK_PAGE - 1) / DISK_PAGE, (gint64)AXIS_WEB_LIST_PAGE_MAX);
		HtmxNode *pager = axis_web_pager_new(work->page, pages, disk_page_href, work->show);

		if (pager != NULL)
			ADD(content, pager);
	}
	return axis_web_page_respond(request, "Music on disk", HTMX_NODE(content));
}

static HtmxResponse *
handle_disk(HtmxRequest *request, GHashTable *params, gpointer user_data)
{
	DiskWork *work = g_new0(DiskWork, 1);
	const gchar *show = htmx_request_get_query_param(request, "show");
	guint i;

	(void)params;
	work->show = g_strdup("asked");
	for (i = 0; show != NULL && i < G_N_ELEMENTS(shows); i++) {
		if (strcmp(show, shows[i].show) == 0) {
			g_free(work->show);
			work->show = g_strdup(shows[i].show);
		}
	}
	work->unit_id = number_of(htmx_request_get_query_param(request, "unit"));
	work->page = axis_web_list_page_asked(request);
	return axis_music_web_dispatch(user_data, request, disk_run, disk_done, work, disk_work_free);
}

/* An answer, or a search. */
typedef struct
{
	gboolean  search;
	gint64    unit_id;
	gint64    title_id;
	gchar    *artist;
	gchar    *album;
	gchar    *user;
	GError   *error;
} AnswerWork;

static void
answer_work_free(gpointer data)
{
	AnswerWork *work = data;

	g_free(work->artist);
	g_free(work->album);
	g_free(work->user);
	g_clear_error(&work->error);
	g_free(work);
}

static void
answer_run(
	AxisMusic *self,
	gpointer   data
){
	AnswerWork *work = data;

	if (work->search)
		(void)axis_music_disk_search(self, work->unit_id, work->artist, work->album, work->user, &work->error);
	else
		(void)axis_music_disk_answer(self, work->unit_id, work->title_id, work->user, &work->error);
}

static HtmxResponse *
answer_done(
	AxisMusic   *self,
	HtmxRequest *request,
	gpointer     data
){
	AnswerWork *work = data;
	g_autofree gchar *location = NULL;

	(void)self;
	if (work->error != NULL) {
		g_autofree gchar *message = NULL;
		guint status;

		if (work->error->domain != AXIS_MUSIC_ERROR)
			return axis_web_internal_error(request, work->error);
		message = sentence_of(work->error);
		status = work->error->code == AXIS_MUSIC_ERROR_NOT_FOUND ? 404 :
			work->error->code == AXIS_MUSIC_ERROR_INVALID ? 400 : 409;
		return axis_web_error_respond(request, status, work->search ? "Not searched" : "Not saved", message);
	}
	location = g_strdup_printf("/music/on-disk?unit=%" G_GINT64_FORMAT, work->unit_id);
	if (work->search) {
		axis_web_storage_audit(request, "music folder %" G_GINT64_FORMAT ": its album searched for", work->unit_id);
		return axis_web_place_redirect(request, location, "searching", NULL);
	}
	axis_web_storage_audit(request, "music folder %" G_GINT64_FORMAT ": answered %" G_GINT64_FORMAT, work->unit_id,
		work->title_id);
	return axis_web_place_redirect(request, location, work->title_id > 0 ? "answered" : "none", NULL);
}

static HtmxResponse *
handle_answer(HtmxRequest *request, GHashTable *params, gpointer user_data)
{
	AnswerWork *work;
	const gchar *title = htmx_request_get_form_value(request, "title");
	gint64 id = param_id(params);

	if (id <= 0)
		return axis_web_error_respond(request, 404, "Not found", "There is nothing at this address.");
	if (title == NULL || (number_of(title) == 0 && g_strcmp0(title, "0") != 0))
		return axis_web_error_respond(request, 400, "Not saved", "Choose one of the albums Axis asked about.");
	work = g_new0(AnswerWork, 1);
	work->unit_id = id;
	work->title_id = number_of(title);
	work->user = g_strdup(axis_web_request_get_username(request));
	return axis_music_web_dispatch(user_data, request, answer_run, answer_done, work, answer_work_free);
}

static HtmxResponse *
handle_search(HtmxRequest *request, GHashTable *params, gpointer user_data)
{
	AnswerWork *work;
	const gchar *artist = htmx_request_get_form_value(request, "artist");
	const gchar *album = htmx_request_get_form_value(request, "album");
	gint64 id = param_id(params);

	if (id <= 0)
		return axis_web_error_respond(request, 404, "Not found", "There is nothing at this address.");
	if (album == NULL || album[0] == '\0' || strlen(album) > MAX_SEARCH || (artist != NULL && strlen(artist) >
	        MAX_SEARCH))
		return axis_web_error_respond(request, 400, "Not searched", "Enter the title of the album, and its artist if "
			"you know it, in at most 200 bytes each.");
	work = g_new0(AnswerWork, 1);
	work->search = TRUE;
	work->unit_id = id;
	work->artist = artist != NULL && artist[0] != '\0' ? g_strdup(artist) : NULL;
	work->album = g_strdup(album);
	work->user = g_strdup(axis_web_request_get_username(request));
	return axis_music_web_dispatch(user_data, request, answer_run, answer_done, work, answer_work_free);
}

/* ── Missing songs ──────────────────────────────────────────────── */

static const struct
{
	const gchar *word;
	gint         most;
	const gchar *label;
} filters[] = {
	{ "1", 1, "1 song" },
	{ "2", 2, "2 songs" },
	{ "3", 3, "3 songs" },
	{ "5", 5, "5 songs" },
	{ "any", 0, "Any number" },
};

typedef struct
{
	gint        most;
	const gchar *word;
	guint       page;
	gboolean    admin;
	GArray     *ticked;		/* gint64, the confirmation's albums */
	GPtrArray  *tokens;		/* gchar *, posted with them: their folders' tokens */
	gboolean    confirm;
	gboolean    changed;		/* an album's folders are not those the page named: shown again */
	gchar      *user;
	GPtrArray  *albums;		/* AxisMusicMissing */
	GHashTable *facts;		/* title id -> AxisAlbumFacts */
	gint64      total;
	guint       switched;
	GError     *error;
} MissingWork;

static void
missing_work_free(gpointer data)
{
	MissingWork *work = data;

	g_clear_pointer(&work->ticked, g_array_unref);
	g_clear_pointer(&work->tokens, g_ptr_array_unref);
	g_free(work->user);
	g_clear_pointer(&work->albums, g_ptr_array_unref);
	g_clear_pointer(&work->facts, g_hash_table_unref);
	g_clear_error(&work->error);
	g_free(work);
}

/* The token of album @album_id's folders that the confirmation posted. */
static const gchar *
missing_token(
	const MissingWork *work,
	gint64             album_id
){
	guint i;

	for (i = 0; work->tokens != NULL && i < work->ticked->len; i++) {
		if (g_array_index(work->ticked, gint64, i) == album_id)
			return g_ptr_array_index(work->tokens, i);
	}
	return NULL;
}

static void
missing_run(
	AxisMusic *self,
	gpointer   data
){
	MissingWork *work = data;
	g_autoptr(GArray) titles = g_array_new(FALSE, FALSE, sizeof(gint64));
	guint i;

	if (!axis_music_missing_list(self, work->most, work->ticked, work->ticked != NULL ? 0 :
	        (work->page - 1) * MISSING_PAGE, work->ticked != NULL ? MAX_TICKED : MISSING_PAGE, &work->albums,
	        &work->total, &work->error))
		return;
	if (work->confirm) {
		/* Each album's folders as the page named them (stage 4: they stand
		 * for the person's yes to filing beside their songs): when one's are
		 * not, nothing changes and the confirmation is shown again.  Then the
		 * switches of those that are off, on. */
		for (i = 0; i < work->albums->len && !work->changed; i++) {
			const AxisMusicMissing *m = g_ptr_array_index(work->albums, i);

			work->changed = g_strcmp0(missing_token(work, m->album_id), m->token) != 0;
		}
		if (work->changed) {
			work->confirm = FALSE;
			return;
		}
		for (i = 0; i < work->albums->len; i++) {
			const AxisMusicMissing *m = g_ptr_array_index(work->albums, i);

			if (!axis_music_missing_consent(self, m->album_id, missing_token(work, m->album_id), work->user,
			        &work->error))
				return;
		}
		for (i = 0; i < work->albums->len; i++) {
			const AxisMusicMissing *m = g_ptr_array_index(work->albums, i);

			if (m->get_missing)
				continue;
			if (!axis_music_set_switch(self, m->album_id, TRUE, work->user, &work->error))
				return;
			work->switched++;
		}
		return;
	}
	for (i = 0; i < work->albums->len; i++)
		g_array_append_val(titles, ((const AxisMusicMissing *)g_ptr_array_index(work->albums, i))->title_id);
	(void)axis_music_find_titles(self, titles, &work->facts, &work->error);
}

static gchar *
missing_page_href(
	guint    page,
	gpointer data
){
	return g_strdup_printf("/music/missing?most=%s&page=%u", (const gchar *)data, page);
}

static HtmxNode *
filter_nav(const gchar *word)
{
	HtmxNav *nav = htmx_nav_new();
	HtmxUl *list = htmx_ul_new();
	guint i;

	htmx_element_add_class(HTMX_ELEMENT(nav), "tabs");
	htmx_element_set_attribute(HTMX_ELEMENT(nav), "aria-label", "Albums that lack at most");
	for (i = 0; i < G_N_ELEMENTS(filters); i++) {
		HtmxLi *item = htmx_li_new();
		g_autofree gchar *href = g_strdup_printf("/music/missing?most=%s", filters[i].word);
		g_autofree gchar *label = i + 1 < G_N_ELEMENTS(filters) ? g_strdup_printf("At most %s", filters[i].label) :
			g_strdup(filters[i].label);

		if (g_strcmp0(word, filters[i].word) == 0) {
			HtmxSpan *here = htmx_span_new();

			htmx_element_set_attribute(HTMX_ELEMENT(here), "aria-current", "page");
			htmx_node_set_text_content(HTMX_NODE(here), label);
			ADD(item, here);
		} else {
			ADD(item, axis_web_browser_link(href, label));
		}
		ADD(list, item);
	}
	ADD(nav, list);
	return HTMX_NODE(nav);
}

static HtmxResponse *
missing_list_done(
	HtmxRequest *request,
	MissingWork *work
){
	static const AxisWebColumn columns[] = {
		{ "Album", AXIS_WEB_COL_NAME },
		{ "Songs", AXIS_WEB_COL_TEXT },
		{ "Missing", AXIS_WEB_COL_TEXT },
		{ "State", AXIS_WEB_COL_TEXT },
		{ "Switch", AXIS_WEB_COL_TEXT },
		{ NULL, 0 }
	};
	static const AxisWebColumn admin_columns[] = {
		{ "Get", AXIS_WEB_COL_TEXT },
		{ "Album", AXIS_WEB_COL_NAME },
		{ "Songs", AXIS_WEB_COL_TEXT },
		{ "Missing", AXIS_WEB_COL_TEXT },
		{ "State", AXIS_WEB_COL_TEXT },
		{ "Switch", AXIS_WEB_COL_TEXT },
		{ NULL, 0 }
	};
	g_autoptr(HtmxDiv) content = htmx_div_new();
	const gchar *done = htmx_request_get_query_param(request, "done");
	HtmxNode *table;
	HtmxTbody *body;
	guint i;

	ADD(content, heading(1, "Missing songs"));
	ADD(content, axis_web_page_intro("The albums in Music that have some of their songs and lack a few. Turn on "
		"\"Get the missing songs\" for the ones you want whole."));
	if (g_strcmp0(done, "getting") == 0)
		ADD(content, axis_web_storage_text("notice notice-ok", "Axis looks for the missing songs of those albums now. "
			"Each album's page says how its search goes."));
	ADD(content, filter_nav(work->word));
	if (work->albums->len == 0) {
		ADD(content, axis_web_storage_text("no-results", work->most > 0 ? "No album lacks that few songs." :
			"No album in Music lacks some of its songs."));
		return axis_web_page_respond(request, "Missing songs", HTMX_NODE(content));
	}
	table = work->admin ? axis_web_table_new("music-missing", admin_columns) :
		axis_web_table_new("music-missing", columns);
	body = htmx_tbody_new();
	for (i = 0; i < work->albums->len; i++) {
		const AxisMusicMissing *m = g_ptr_array_index(work->albums, i);
		const AxisAlbumFacts *facts = work->facts != NULL ? g_hash_table_lookup(work->facts, &m->title_id) : NULL;
		g_autofree gchar *href = g_strdup_printf("/music/albums/%" G_GINT64_FORMAT, m->album_id);
		g_autofree gchar *songs = g_strdup_printf("%d of %d", m->songs, m->tracks);
		g_autofree gchar *lacking = g_strdup_printf("%d", m->tracks - m->songs);
		HtmxTr *row = htmx_tr_new();
		HtmxTd *cell;

		if (work->admin) {
			g_autofree gchar *name = g_strdup_printf("album-%" G_GINT64_FORMAT, m->album_id);
			g_autofree gchar *label = g_strdup_printf("Get the missing songs of %s", m->label);
			HtmxInput *box = htmx_input_new(HTMX_INPUT_CHECKBOX);

			htmx_input_set_name(box, name);
			htmx_input_set_value(box, "yes");
			htmx_element_set_attribute(HTMX_ELEMENT(box), "aria-label", label);
			cell = htmx_td_new();
			ADD(cell, box);
			ADD(row, cell);
		}
		cell = htmx_td_new();
		ADD(cell, axis_web_browser_link(href, m->label));
		ADD(row, cell);
		ADD(row, htmx_td_new_with_text(songs));
		ADD(row, htmx_td_new_with_text(lacking));
		ADD(row, htmx_td_new_with_text(facts != NULL ? axis_album_state_label(axis_album_derive(facts, NULL)) :
			"Partly in library"));
		ADD(row, htmx_td_new_with_text(m->get_missing ? "On: Axis looks for them" : "Off"));
		ADD(body, row);
	}
	ADD(table, body);
	if (work->admin) {
		HtmxNode *form = axis_web_auth_post_form(request, "/music/missing/get");

		ADD(form, table);
		ADD(form, axis_web_auth_button("Get the missing songs", axis_web_action_class(AXIS_WEB_ACTION_MAIN)));
		ADD(content, form);
	} else {
		ADD(content, table);
	}
	if (work->total > MISSING_PAGE) {
		guint pages = (guint)MIN((work->total + MISSING_PAGE - 1) / MISSING_PAGE, (gint64)AXIS_WEB_LIST_PAGE_MAX);
		HtmxNode *pager = axis_web_pager_new(work->page, pages, missing_page_href, (gpointer)work->word);

		if (pager != NULL)
			ADD(content, pager);
	}
	return axis_web_page_respond(request, "Missing songs", HTMX_NODE(content));
}

/* "Get the missing songs": where an album's songs go, and which it skips
 * (stage 4: every folder of the person's named). */
static gchar *
missing_where(const AxisMusicMissing *m)
{
	g_autoptr(GString) out = g_string_new(NULL);
	g_autofree gchar *lacking = m->lacking != NULL ? names_of_list(m->lacking, 30) : g_strdup("");
	g_autofree gchar *having = m->having != NULL && m->having->len > 0 ? names_of_list(m->having, 30) : NULL;
	g_autofree gchar *others = m->others != NULL && m->others->len > 0 ? names_of_list(m->others, 10) : NULL;
	guint lacks = m->lacking != NULL ? m->lacking->len : 0;

	if (m->folder != NULL && m->folder_person)
		g_string_append_printf(out, "Axis files the %u it lacks (%s) into your folder %s, beside your songs there",
			lacks, lacking, m->folder);
	else if (m->folder != NULL && others == NULL)
		g_string_append_printf(out, "Axis files the %u it lacks (%s) into its folder %s", lacks, lacking, m->folder);
	else if (others != NULL)
		g_string_append_printf(out, "Axis asks you before it files the %u it lacks (%s), as it does not know which "
			"of your folders is the album's", lacks, lacking);
	else
		g_string_append_printf(out, "Axis files the %u it lacks (%s) into the album's own folder, as the naming "
			"setting names it", lacks, lacking);
	if (having != NULL)
		g_string_append_printf(out, ", and skips the %u it has (%s)", m->having->len, having);
	g_string_append_c(out, '.');
	if (others != NULL)
		g_string_append_printf(out, " Your %s with songs of it, %s, %s left as %s, and %s songs are skipped too.",
			m->others->len == 1 ? "other folder" : "other folders", others, m->others->len == 1 ? "is" : "are",
			m->others->len == 1 ? "it is" : "they are", m->others->len == 1 ? "its" : "their");
	if (m->folder == NULL && others == NULL)
		g_string_append(out, " Where your library has songs of it that Axis has not linked, its import asks you "
			"first.");
	return g_string_free(g_steal_pointer(&out), FALSE);
}

static HtmxResponse *
missing_done(
	AxisMusic   *self,
	HtmxRequest *request,
	gpointer     data
){
	MissingWork *work = data;
	g_autoptr(HtmxDiv) content = htmx_div_new();
	g_autofree gchar *outcome = NULL;
	g_autofree gchar *songs_words = NULL;
	g_autofree gchar *albums_words = NULL;
	HtmxUl *list;
	HtmxNode *form;
	gint64 songs = 0;
	guint i;

	(void)self;
	if (work->error != NULL) {
		if (work->error->domain == AXIS_MUSIC_ERROR) {
			g_autofree gchar *message = sentence_of(work->error);

			return axis_web_error_respond(request, work->error->code == AXIS_MUSIC_ERROR_NOT_FOUND ? 404 : 409,
				"Not changed", message);
		}
		return axis_web_internal_error(request, work->error);
	}
	if (work->ticked == NULL)
		return missing_list_done(request, work);
	if (work->confirm) {
		axis_web_storage_audit(request, "missing songs of %u albums asked for", work->switched);
		return axis_web_place_redirect(request, "/music/missing", "getting", NULL);
	}
	/* The confirmation. */
	if (work->albums->len == 0)
		return axis_web_error_respond(request, 409, "Nothing to get", "None of the albums you ticked lacks songs "
			"now.");
	for (i = 0; i < work->albums->len; i++) {
		const AxisMusicMissing *m = g_ptr_array_index(work->albums, i);

		songs += m->tracks - m->songs;
	}
	ADD(content, heading(1, "Get the missing songs?"));
	if (work->changed)
		ADD(content, axis_web_storage_text("notice", "The folders of an album changed since the page was shown. "
			"Nothing was changed: read it again below."));
	songs_words = songs == 1 ? g_strdup("the 1 missing song") : g_strdup_printf("the %" G_GINT64_FORMAT " missing "
		"songs", songs);
	albums_words = work->albums->len == 1 ? g_strdup("this album") : g_strdup_printf("these %u albums",
		work->albums->len);
	outcome = g_strdup_printf("Axis looks for %s of %s. Nothing that is there now changes.", songs_words,
		albums_words);
	ADD(content, axis_web_storage_text(NULL, outcome));
	list = htmx_ul_new();
	for (i = 0; i < work->albums->len; i++) {
		const AxisMusicMissing *m = g_ptr_array_index(work->albums, i);
		g_autofree gchar *where = missing_where(m);
		g_autofree gchar *text = g_strdup_printf("%s: %d of %d songs, %d missing%s. %s", m->label, m->songs, m->tracks,
			m->tracks - m->songs, m->get_missing ? " (Axis looks for them already)" : "", where);

		ADD(list, htmx_li_new_with_text(text));
	}
	ADD(content, list);
	ADD(content, axis_web_storage_text("help", "Each album's switch is turned on: Axis searches for it on its "
		"schedule and takes only the songs it lacks, where it says above. It replaces no file, and files no second "
		"copy of a song in the folders named above. When the folders of an album are not as named above by the "
		"time a download comes in, its import asks you first."));
	form = axis_web_auth_post_form(request, "/music/missing/get");
	ADD(form, axis_web_auth_hidden("confirm", "yes"));
	for (i = 0; i < work->albums->len; i++) {
		const AxisMusicMissing *m = g_ptr_array_index(work->albums, i);
		g_autofree gchar *name = g_strdup_printf("album-%" G_GINT64_FORMAT, m->album_id);
		g_autofree gchar *folders = g_strdup_printf("folders-%" G_GINT64_FORMAT, m->album_id);

		ADD(form, axis_web_auth_hidden(name, "yes"));
		ADD(form, axis_web_auth_hidden(folders, m->token != NULL ? m->token : ""));
	}
	ADD(form, axis_web_auth_button("Get the missing songs", axis_web_action_class(AXIS_WEB_ACTION_MAIN)));
	ADD(content, form);
	ADD(content, line_with_link(NULL, "/music/missing", "Go back to Missing songs", NULL));
	return axis_web_page_respond(request, "Get the missing songs?", HTMX_NODE(content));
}

static HtmxResponse *
handle_missing(HtmxRequest *request, GHashTable *params, gpointer user_data)
{
	MissingWork *work = g_new0(MissingWork, 1);
	const gchar *most = htmx_request_get_query_param(request, "most");
	guint i;

	(void)params;
	work->most = 3;
	work->word = "3";
	for (i = 0; most != NULL && i < G_N_ELEMENTS(filters); i++) {
		if (strcmp(most, filters[i].word) == 0) {
			work->most = filters[i].most;
			work->word = filters[i].word;
		}
	}
	work->page = axis_web_list_page_asked(request);
	work->admin = axis_web_request_is_admin(request);
	return axis_music_web_dispatch(user_data, request, missing_run, missing_done, work, missing_work_free);
}

static HtmxResponse *
handle_missing_get(HtmxRequest *request, GHashTable *params, gpointer user_data)
{
	MissingWork *work = g_new0(MissingWork, 1);
	GHashTable *fields = htmx_request_get_form_data(request);
	GHashTableIter iter;
	gpointer key;
	gpointer value;

	(void)params;
	work->ticked = g_array_new(FALSE, FALSE, sizeof(gint64));
	work->tokens = g_ptr_array_new_with_free_func(g_free);
	if (fields != NULL) {
		g_hash_table_iter_init(&iter, fields);
		while (g_hash_table_iter_next(&iter, &key, &value)) {
			gint64 id;

			if (!g_str_has_prefix(key, "album-") || g_strcmp0(value, "yes") != 0)
				continue;
			id = number_of((const gchar *)key + strlen("album-"));
			if (id <= 0 || work->ticked->len >= MAX_TICKED) {
				missing_work_free(work);
				return axis_web_error_respond(request, 400, "Not changed", "Tick at most 500 albums at a time.");
			}
			g_array_append_val(work->ticked, id);
			{
				g_autofree gchar *name = g_strdup_printf("folders-%" G_GINT64_FORMAT, id);
				const gchar *token = g_hash_table_lookup(fields, name);

				g_ptr_array_add(work->tokens, token != NULL ? g_strdup(token) : NULL);
			}
		}
	}
	if (work->ticked->len == 0) {
		missing_work_free(work);
		return axis_web_error_respond(request, 400, "Not changed", "Tick the albums whose missing songs Axis is to "
			"get.");
	}
	work->confirm = axis_web_storage_form_yes(request, "confirm");
	work->user = g_strdup(axis_web_request_get_username(request));
	work->word = "any";
	work->page = 1;
	return axis_music_web_dispatch(user_data, request, missing_run, missing_done, work, missing_work_free);
}

/* ── The notice ─────────────────────────────────────────────────── */

/* At most this many folders that wait, and Music on disk's counted notice
 * gives way to one for each folder again. */
#define AXIS_MUSIC_DISK_SINGLES_BACK 3

/* One notice for each album folder that waits for a person, naming it and
 * linking to its row; more than AXIS_ATTENTION_MAX_OF_A_KIND, one that
 * counts them and links to the list, which stays until at most
 * AXIS_MUSIC_DISK_SINGLES_BACK wait: a count that moves between 5 and 6
 * raises no new notice at each move. */
static gboolean
disk_source(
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

	/* Off, Music on disk answers 404: no notice links there. */
	if (self->pool == NULL || axis_music_provider(self) == NULL)
		return TRUE;
	if (!axis_db_pool_query_bounded(self->pool, "SELECT id, shown, count(*) OVER () FROM music_disk_unit"
	        " WHERE state = 'asked' AND gone_at IS NULL ORDER BY id DESC LIMIT 6", reading->deadline_ms, &result,
	        error))
		return FALSE;
	n = axis_db_result_get_n_rows(result);
	if (n > 0)
		axis_db_result_get_int64(result, 0, 2, &total);
	counted = total > AXIS_ATTENTION_MAX_OF_A_KIND || (g_atomic_int_get(&self->disk_counted) &&
		total > AXIS_MUSIC_DISK_SINGLES_BACK);
	g_atomic_int_set(&self->disk_counted, counted ? 1 : 0);
	if (n == 0)
		return TRUE;
	if (counted) {
		g_autofree gchar *text = g_strdup_printf("%" G_GINT64_FORMAT " album folders in Music wait for you. Axis is "
			"not sure which album each one is.", total);
		AxisAttentionItem *item;
		gint64 newest = 0;

		axis_db_result_get_int64(result, 0, 0, &newest);
		item = axis_attention_item_new("music.on_disk", "", AXIS_ATTENTION_WAITING, (guint64)total, newest);
		axis_attention_item_say(item, text, NULL, NULL);
		axis_attention_item_link(item, "/music/on-disk?show=asked", "Open Music on disk");
		g_ptr_array_add(items, item);
		return TRUE;
	}
	for (i = 0; i < n; i++) {
		const gchar *id = axis_db_result_get_text(result, i, 0);
		g_autofree gchar *href = g_strdup_printf("/music/on-disk?unit=%s", id);
		AxisAttentionItem *item;
		gint64 number = 0;

		axis_db_result_get_int64(result, i, 0, &number);
		item = axis_attention_item_new("music.on_disk", id, AXIS_ATTENTION_WAITING, 1, number);
		axis_attention_item_say(item, "The folder ", axis_db_result_get_text(result, i, 1), " in Music waits for you. "
			"Axis is not sure which album it is.");
		axis_attention_item_link(item, href, "Answer on Music on disk");
		g_ptr_array_add(items, item);
	}
	return TRUE;
}

/* ── The routes ─────────────────────────────────────────────────── */

void
axis_music_web_disk_register(
	AxisMusic *self,
	AxisWeb   *web
){
	axis_web_add_attention_source(web, "the album folders on disk", disk_source, self);
	axis_web_route_full(web, HTMX_METHOD_GET, "/music/on-disk", AXIS_WEB_ROUTE_ADMIN, handle_disk, self);
	axis_web_route_full(web, HTMX_METHOD_POST, "/music/on-disk/:id/answer", AXIS_WEB_ROUTE_ADMIN, handle_answer, self);
	axis_web_route_full(web, HTMX_METHOD_POST, "/music/on-disk/:id/search", AXIS_WEB_ROUTE_ADMIN, handle_search, self);
	axis_web_route_full(web, HTMX_METHOD_GET, "/music/missing", AXIS_WEB_ROUTE_DEFAULT, handle_missing, self);
	axis_web_route_full(web, HTMX_METHOD_POST, "/music/missing/get", AXIS_WEB_ROUTE_ADMIN, handle_missing_get, self);
}
