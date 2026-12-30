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
 *   POST /music/on-disk/ticks           the list again with every box of the
 *                                       page ticked or none (tick=page, none),
 *                                       or every folder of the list
 *                                       (tick=every).  Nothing is stored
 *   POST /music/on-disk/confirm         the ticked folders at once: see
 *                                       axis-music-web-disk-confirm.c
 *   POST /music/on-disk/:id/answer      a person's answer to a folder that
 *                                       waits (title=<album's title id>, or 0
 *                                       for "It is none of these"; found=yes:
 *                                       an album of their own search)
 *   GET  /music/on-disk/:id/search      the search for its album: in the
 *                                       folder's card with htmx (close=1 puts
 *                                       it away), a page of its own without
 *   GET  /music/on-disk/:id/results     what that search finds (artist=,
 *                                       album=), for htmx
 *   POST /music/on-disk/:id/search      the same search left to the job
 *                                       (artist=, album=), without script
 *
 * An answer and a search come back to the list they were made on (show=,
 * page=; one=yes: the folder's own page), at the folder's card, which then says
 * what became of it.  With htmx the card alone is replaced.
 *   GET  /music/missing                 the albums that lack a few songs
 *                                       (most=1, 2, 3, 5 or any; page=)
 *   POST /music/missing/get             "Get the missing songs" of the ticked
 *                                       albums (album-<id>=yes): the
 *                                       confirmation, then with confirm=yes
 *                                       their switches on (administrators)
 *
 * No page waits for MusicBrainz or reads a file.  The search in a card asks it
 * behind the page (web/axis-web-music-ask.h); an answer and a search left to
 * the job are written for it (axis-music-identify.c), which acts on them in its
 * next run.  Every action is an administrator's.
 */

#include "modules/music/axis-music-private.h"

#include <string.h>

#include "web/axis-web-action-row.h"
#include "web/axis-web-attention.h"
#include "web/axis-web-auth-private.h"
#include "web/axis-web-browser-private.h"
#include "web/axis-web-music-ask.h"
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

/* Where a card is, and where what is pressed in it comes back to. */
typedef struct
{
	const gchar *show;	/* one of shows[] */
	guint        page;
	gboolean     one;	/* the folder's own page */
} Place;

typedef struct
{
	Place                  place;
	gint64                 unit_id;
	gint64                 also;	/* the folder the page came back to, 0 for none */
	gboolean               every;	/* every folder with a proposal is ticked, on every page */
	gboolean               all_here;	/* every box of the page */
	GArray                *left;	/* what a confirmation left out: its folders */
	GPtrArray             *left_words;
	GHashTable            *names;	/* ... and their names */
	AxisMusicDiskProgress  progress;
	GPtrArray             *units;	/* AxisMusicDiskUnit */
	gint64                 total;
	GError                *error;
} DiskWork;

static void
disk_work_free(gpointer data)
{
	DiskWork *work = data;

	g_clear_pointer(&work->left, g_array_unref);
	g_clear_pointer(&work->left_words, g_ptr_array_unref);
	g_clear_pointer(&work->names, g_hash_table_unref);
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

	if (!axis_music_disk_progress(self, &work->progress, &work->error) ||
	    !axis_music_disk_list(self, work->place.show, work->unit_id, work->also, (work->place.page - 1) * DISK_PAGE,
	        DISK_PAGE, &work->units, &work->total, &work->error))
		return;
	/* (The last page, when the answers left fewer than there were.) */
	if (work->units->len == 0 && work->total > 0 && work->place.page > 1) {
		g_clear_pointer(&work->units, g_ptr_array_unref);
		work->place.page = (guint)((work->total + DISK_PAGE - 1) / DISK_PAGE);
		if (!axis_music_disk_list(self, work->place.show, 0, work->also, (work->place.page - 1) * DISK_PAGE, DISK_PAGE,
		        &work->units, &work->total, &work->error))
			return;
	}
	if (work->left != NULL && work->left->len > 0)
		(void)axis_music_disk_names(self, work->left, &work->names, &work->error);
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

	htmx_element_add_class(HTMX_ELEMENT(list), "tabs");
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

/* The address of @place, or of the page of folder @unit_id for its own page. */
static gchar *
place_href(
	const Place *place,
	gint64       unit_id
){
	return place->one ? g_strdup_printf("/music/on-disk?unit=%" G_GINT64_FORMAT, unit_id) :
		g_strdup_printf("/music/on-disk?show=%s&page=%u", place->show, place->page);
}

/* The place that a form or a link of a card carries. */
static void
place_read(
	HtmxRequest *request,
	gboolean     form,
	Place       *place
){
	const gchar *show = form ? htmx_request_get_form_value(request, "show") : htmx_request_get_query_param(request,
		"show");
	const gchar *page = form ? htmx_request_get_form_value(request, "page") : htmx_request_get_query_param(request,
		"page");
	const gchar *one = form ? htmx_request_get_form_value(request, "one") : htmx_request_get_query_param(request, "one");
	guint i;

	place->show = shows[0].show;
	for (i = 0; i < G_N_ELEMENTS(shows); i++) {
		if (g_strcmp0(show, shows[i].show) == 0)
			place->show = shows[i].show;
	}
	place->page = (guint)CLAMP(number_of(page), 1, (gint64)AXIS_WEB_LIST_PAGE_MAX);
	place->one = g_strcmp0(one, "yes") == 0;
}

static void
place_fields(
	HtmxNode    *form,
	const Place *place
){
	g_autofree gchar *page = g_strdup_printf("%u", place->page);

	ADD(form, axis_web_auth_hidden("show", place->show));
	ADD(form, axis_web_auth_hidden("page", page));
	if (place->one)
		ADD(form, axis_web_auth_hidden("one", "yes"));
}

/* "/music/on-disk/5/search?show=asked&page=2" */
static gchar *
search_href(
	const Place *place,
	gint64       unit_id
){
	return g_strdup_printf("/music/on-disk/%" G_GINT64_FORMAT "/search?show=%s&page=%u%s", unit_id, place->show,
		place->page, place->one ? "&one=yes" : "");
}

/* @form, or a link, asked for by htmx: what comes back takes the place of
 * @target.  Without script it goes where it goes. */
static void
in_place(
	HtmxNode    *node,
	const gchar *verb,
	const gchar *path,
	const gchar *target
){
	htmx_element_set_attribute(HTMX_ELEMENT(node), verb, path);
	htmx_element_set_attribute(HTMX_ELEMENT(node), "hx-target", target);
	htmx_element_set_attribute(HTMX_ELEMENT(node), "hx-swap", "outerHTML");
}

/* An answer's button in a card's row. */
static void
answer_button(
	AxisWebActionRow  *row,
	AxisWebActionKind  kind,
	const Place       *place,
	gint64             unit_id,
	gint64             title_id,
	const gchar       *label
){
	g_autofree gchar *action = g_strdup_printf("/music/on-disk/%" G_GINT64_FORMAT "/answer", unit_id);
	g_autofree gchar *target = g_strdup_printf("#unit-%" G_GINT64_FORMAT, unit_id);
	g_autofree gchar *value = g_strdup_printf("%" G_GINT64_FORMAT, title_id);
	HtmxNode *form = axis_web_action_row_post(row, kind, action, label);

	ADD(form, axis_web_auth_hidden("title", value));
	place_fields(form, place);
	in_place(form, "hx-post", action, target);
}

/* The way to the search, which opens under the card's row with htmx. */
static HtmxNode *
search_link(
	const Place *place,
	gint64       unit_id
){
	g_autofree gchar *href = search_href(place, unit_id);
	g_autofree gchar *target = g_strdup_printf("#unit-%" G_GINT64_FORMAT "-search", unit_id);
	HtmxNode *link = axis_web_action_link_new(AXIS_WEB_ACTION_PLAIN, href, "Search for the album");

	in_place(link, "hx-get", href, target);
	return link;
}

/* Where it opens. */
static HtmxNode *
search_part(gint64 unit_id)
{
	HtmxDiv *part = htmx_div_new();
	g_autofree gchar *id = g_strdup_printf("unit-%" G_GINT64_FORMAT "-search", unit_id);

	htmx_element_set_id(HTMX_ELEMENT(part), id);
	return HTMX_NODE(part);
}

/* A folder's box, which says the album it stands for: its value is that
 * album, so that a yes is never given to another than the one shown. */
static HtmxNode *
tick_box(
	const AxisMusicDiskUnit      *unit,
	const AxisMusicDiskCandidate *candidate,
	gboolean                      ticked
){
	HtmxDiv *line = htmx_div_new();
	HtmxInput *box = htmx_input_new(HTMX_INPUT_CHECKBOX);
	HtmxLabel *label;
	HtmxBdi *album = htmx_bdi_new();
	HtmxSpan *before = htmx_span_new();
	g_autofree gchar *id = g_strdup_printf("tick-%" G_GINT64_FORMAT, unit->id);
	g_autofree gchar *name = g_strdup_printf("folder-%" G_GINT64_FORMAT, unit->id);
	g_autofree gchar *value = g_strdup_printf("%" G_GINT64_FORMAT, candidate->title_id);

	htmx_element_add_class(HTMX_ELEMENT(line), "field-check");
	htmx_element_add_class(HTMX_ELEMENT(line), "disk-tick");
	htmx_element_set_id(HTMX_ELEMENT(box), id);
	htmx_input_set_name(box, name);
	htmx_input_set_value(box, value);
	htmx_element_set_attribute(HTMX_ELEMENT(box), "form", "disk-ticks");
	htmx_element_set_attribute(HTMX_ELEMENT(box), "autocomplete", "off");
	if (ticked)
		htmx_element_set_attribute(HTMX_ELEMENT(box), "checked", "checked");
	ADD(line, box);
	label = htmx_label_new_for(id);
	htmx_node_set_text_content(HTMX_NODE(before), "Proposed album: ");
	htmx_node_set_text_content(HTMX_NODE(album), candidate->label);
	ADD(label, before);
	ADD(label, album);
	ADD(line, label);
	return HTMX_NODE(line);
}

/* Whether a folder has one album proposed, and so a box. */
static gboolean
is_proposed(const AxisMusicDiskUnit *unit)
{
	return g_strcmp0(unit->state, "asked") == 0 && unit->candidates != NULL && unit->candidates->len == 1;
}

/* A folder's card.  @said: what a person just did is said in it as the
 * notice; @problem (nullable): why that was not done.  @work (nullable): the
 * list, whose folders may be ticked. */
static HtmxNode *
unit_card(
	HtmxRequest              *request,
	const AxisMusicDiskUnit  *unit,
	const Place              *place,
	const DiskWork           *work,
	gboolean                  said,
	const gchar              *problem
){
	HtmxNode *card = axis_web_storage_card(unit->shown != NULL ? unit->shown : "A folder");
	g_autofree gchar *id = g_strdup_printf("unit-%" G_GINT64_FORMAT, unit->id);
	g_autofree gchar *where = g_strdup_printf("%d audio %s in the library folder %s.", unit->files, unit->files == 1 ?
		"file" : "files", unit->root_name != NULL ? unit->root_name : "of Music");
	const gchar *notice = said ? "notice notice-ok" : NULL;

	htmx_element_set_id(HTMX_ELEMENT(card), id);
	if (problem != NULL)
		ADD(card, axis_web_storage_text("notice notice-warning", problem));
	ADD(card, axis_web_storage_text(NULL, where));
	if (g_strcmp0(unit->state, "pending") == 0) {
		if (unit->answer_label != NULL) {
			g_autofree gchar *text = g_strdup_printf("You said this is %s. Axis links the files that fit on its next pass, "
				"usually within a minute.", unit->answer_label);

			ADD(card, axis_web_storage_text(notice, text));
		} else if (unit->person) {
			ADD(card, axis_web_storage_text(notice, "Axis looks the album up at MusicBrainz on its next pass, ahead of the "
				"other folders, as you asked."));
		}
		if (unit->problem != NULL && unit->waits)
			ADD(card, axis_web_storage_text("notice", unit->problem));
		else if (!unit->person)
			ADD(card, axis_web_storage_text(NULL, "Axis has not checked this folder yet."));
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
	if (g_strcmp0(unit->state, "asked") == 0) {
		AxisWebActionRow *row = axis_web_action_row_new(request);
		guint i;

		if (unit->reason != NULL)
			ADD(card, axis_web_storage_text(NULL, unit->reason));
		/* One album asked about: the reason names it, and the answer is
		 * yes or no.  Several: each listed, and one button each. */
		if (unit->candidates != NULL && unit->candidates->len == 1) {
			const AxisMusicDiskCandidate *c = g_ptr_array_index(unit->candidates, 0);

			if (work != NULL)
				ADD(card, tick_box(unit, c, work->all_here));
			answer_button(row, AXIS_WEB_ACTION_MAIN, place, unit->id, c->title_id, "Yes, it is this album");
			answer_button(row, AXIS_WEB_ACTION_PLAIN, place, unit->id, 0, "No, it is another album");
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

				answer_button(row, AXIS_WEB_ACTION_PLAIN, place, unit->id, c->title_id, label);
			}
			answer_button(row, AXIS_WEB_ACTION_PLAIN, place, unit->id, 0, "None of these");
		}
		axis_web_action_row_add(row, AXIS_WEB_ACTION_PLAIN, search_link(place, unit->id));
		ADD(card, axis_web_action_row_end(row));
		ADD(card, search_part(unit->id));
		return card;
	}
	if (said)
		ADD(card, axis_web_storage_text(notice, "Saved. Axis lists this folder as not recognized and leaves it alone. To "
			"name the album, search for it."));
	else if (unit->reason != NULL)
		ADD(card, axis_web_storage_text(NULL, unit->reason));
	/* Not recognized: an album folder may be searched for. */
	if (g_strcmp0(unit->kind, "album") == 0 && g_strcmp0(unit->code, "too_many") != 0) {
		AxisWebActionRow *row = axis_web_action_row_new(request);

		axis_web_action_row_add(row, AXIS_WEB_ACTION_PLAIN, search_link(place, unit->id));
		ADD(card, axis_web_action_row_end(row));
		ADD(card, search_part(unit->id));
	}
	return card;
}

static gchar *
disk_page_href(
	guint    page,
	gpointer data
){
	return g_strdup_printf("/music/on-disk?show=%s&page=%u", (const gchar *)data, page);
}

/* What a confirmation did: how many it confirmed, and each it left out by
 * name, with why and the way to it. */
static HtmxNode *
confirmed_notice(
	HtmxRequest    *request,
	const DiskWork *work
){
	const gint64 n = number_of(htmx_request_get_query_param(request, "confirmed"));
	const gint64 more = number_of(htmx_request_get_query_param(request, "more"));
	const guint left = work->left != NULL ? work->left->len : 0;
	const gint64 out = (gint64)left + more;
	HtmxDiv *notice;
	HtmxUl *list;
	g_autoptr(GString) text = g_string_new(NULL);
	guint i;

	if (n == 0 && left == 0)
		return NULL;
	notice = htmx_div_new();
	htmx_element_add_class(HTMX_ELEMENT(notice), "notice");
	htmx_element_add_class(HTMX_ELEMENT(notice), left > 0 ? "notice-warning" : "notice-ok");
	htmx_element_set_attribute(HTMX_ELEMENT(notice), "role", "status");
	if (n > 0)
		g_string_append_printf(text, "Axis confirmed %" G_GINT64_FORMAT " %s, and links the files that fit on its next "
			"passes.", n, n == 1 ? "folder" : "folders");
	if (left > 0)
		g_string_append_printf(text, "%s%" G_GINT64_FORMAT " %s not confirmed:", n > 0 ? " " : "", out, out == 1 ?
			"folder was" : "folders were");
	ADD(notice, axis_web_storage_text(NULL, text->str));
	if (left == 0)
		return HTMX_NODE(notice);
	list = htmx_ul_new();
	for (i = 0; i < left; i++) {
		const gint64 id = g_array_index(work->left, gint64, i);
		const gchar *name = work->names != NULL ? g_hash_table_lookup(work->names, &id) : NULL;
		g_autofree gchar *href = g_strdup_printf("/music/on-disk?unit=%" G_GINT64_FORMAT, id);
		g_autofree gchar *why = g_strdup_printf(": %s.", (const gchar *)g_ptr_array_index(work->left_words, i));
		HtmxLi *item = htmx_li_new();
		HtmxSpan *after = htmx_span_new();

		if (name != NULL)
			ADD(item, axis_web_browser_link(href, name));
		htmx_node_set_text_content(HTMX_NODE(after), name != NULL ? why : "A folder that Axis no longer has.");
		ADD(item, after);
		ADD(list, item);
	}
	if (more > 0) {
		g_autofree gchar *rest = g_strdup_printf("And %" G_GINT64_FORMAT " more. Each one that still waits is in the list "
			"below.", more);

		ADD(list, htmx_li_new_with_text(rest));
	}
	ADD(notice, list);
	return HTMX_NODE(notice);
}

static HtmxNode *
disk_notice(HtmxRequest *request)
{
	const gchar *done = htmx_request_get_query_param(request, "done");
	const gchar *text = NULL;

	if (g_strcmp0(done, "none-ticked") == 0)
		return axis_web_storage_text("notice notice-warning", "No folder was ticked, so nothing was confirmed. Tick the "
			"folders whose proposed album is right, and confirm them then.");
	if (axis_web_place_of(request) != NULL)
		return NULL;
	if (g_strcmp0(done, "answered") == 0)
		text = "Saved. Axis applies your answer on its next pass. This folder's card then says what became of it.";
	else if (g_strcmp0(done, "none") == 0)
		text = "Saved. Axis lists this folder as not recognized and leaves it alone. To name the album, search for it.";
	else if (g_strcmp0(done, "searching") == 0)
		text = "Axis looks the album up at MusicBrainz on its next pass, ahead of the other folders.";
	return text != NULL ? axis_web_storage_text("notice notice-ok", text) : NULL;
}

/* A button that sends the ticks as they are and gets the list back with
 * others: with htmx the list alone. */
static HtmxNode *
tick_button(
	const gchar *tick,
	const gchar *label,
	const gchar *where
){
	HtmxButton *button = htmx_button_new_submit();
	g_autofree gchar *id = g_strdup_printf("disk-tick-%s-%s", tick, where);

	htmx_node_set_text_content(HTMX_NODE(button), label);
	htmx_element_set_id(HTMX_ELEMENT(button), id);
	htmx_element_set_attribute(HTMX_ELEMENT(button), "form", "disk-ticks");
	htmx_element_set_attribute(HTMX_ELEMENT(button), "name", "tick");
	htmx_element_set_attribute(HTMX_ELEMENT(button), "value", tick);
	htmx_element_set_attribute(HTMX_ELEMENT(button), "formaction", "/music/on-disk/ticks");
	in_place(HTMX_NODE(button), "hx-post", "/music/on-disk/ticks", "#disk-list");
	htmx_element_set_attribute(HTMX_ELEMENT(button), "hx-select", "#disk-list");
	htmx_element_set_attribute(HTMX_ELEMENT(button), "hx-include", "#disk-ticks");
	return HTMX_NODE(button);
}

/* The row above and below the list. */
static HtmxNode *
tick_row(
	HtmxRequest    *request,
	const DiskWork *work,
	const gchar    *where
){
	AxisWebActionRow *row = axis_web_action_row_new(request);
	HtmxNode *confirm = axis_web_auth_button("Confirm the ticked albums", axis_web_action_class(AXIS_WEB_ACTION_MAIN));

	htmx_element_set_attribute(HTMX_ELEMENT(confirm), "form", "disk-ticks");
	axis_web_action_row_add(row, AXIS_WEB_ACTION_MAIN, confirm);
	axis_web_action_row_add(row, AXIS_WEB_ACTION_PLAIN, tick_button("page", "Tick all on this page", where));
	if (work->total > DISK_PAGE) {
		g_autofree gchar *label = g_strdup_printf("Tick all %" G_GINT64_FORMAT, work->progress.proposed);

		axis_web_action_row_add(row, AXIS_WEB_ACTION_PLAIN, tick_button("every", label, where));
	}
	axis_web_action_row_add(row, AXIS_WEB_ACTION_PLAIN, tick_button("none", "Untick all", where));
	{
		HtmxNode *node = axis_web_action_row_end(row);

		htmx_element_add_class(HTMX_ELEMENT(node), "disk-bar");
		return node;
	}
}

/* The form of the ticks: the boxes are in the cards, which have forms of
 * their own, and name this one. */
static HtmxNode *
tick_form(
	HtmxRequest    *request,
	const DiskWork *work,
	const GString  *here
){
	HtmxNode *form = axis_web_auth_post_form(request, "/music/on-disk/confirm");
	g_autofree gchar *page = g_strdup_printf("%u", work->place.page);

	htmx_element_set_id(HTMX_ELEMENT(form), "disk-ticks");
	ADD(form, axis_web_auth_hidden("page", page));
	ADD(form, axis_web_auth_hidden("here", here->str));
	if (work->every) {
		g_autofree gchar *text = g_strdup_printf("All %" G_GINT64_FORMAT " folders with a proposed album are ticked, on "
			"every page. A box that you untick on this page is left out.", work->progress.proposed);

		ADD(form, axis_web_auth_hidden("every", "yes"));
		ADD(form, axis_web_storage_text("notice", text));
	}
	ADD(form, axis_web_storage_text("help", work->total > DISK_PAGE ? "Tick the folders whose proposed album is right, and "
		"confirm them together. The next page shows what becomes of each before anything is saved. Ticks count for this "
		"page of the list, so confirm them before you open another page." : "Tick the folders whose proposed album is "
		"right, and confirm them together. The next page shows what becomes of each before anything is saved."));
	ADD(form, tick_row(request, work, "above"));
	return form;
}

static HtmxResponse *
disk_done(
	AxisMusic   *self,
	HtmxRequest *request,
	gpointer     data
){
	DiskWork *work = data;
	g_autoptr(HtmxDiv) content = htmx_div_new();
	g_autoptr(GString) here = g_string_new(NULL);
	HtmxDiv *list;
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
	notice = confirmed_notice(request, work);
	if (notice != NULL)
		ADD(content, notice);
	ADD(content, progress_card(&work->progress));
	if (work->unit_id > 0) {
		if (work->units == NULL || work->units->len == 0)
			return axis_web_error_respond(request, 404, "Not found", "Music on disk has no such folder. A scan may "
				"have found that it is gone.");
		ADD(content, line_with_link(NULL, "/music/on-disk?show=asked", "Every folder that waits for you", NULL));
		ADD(content, unit_card(request, g_ptr_array_index(work->units, 0), &work->place, NULL, FALSE, NULL));
		return axis_web_page_respond(request, "Music on disk", HTMX_NODE(content));
	}
	ADD(content, show_nav(work->place.show));
	for (i = 0; i < G_N_ELEMENTS(shows); i++) {
		if (g_strcmp0(shows[i].show, work->place.show) == 0)
			none = shows[i].none;
	}
	if (work->units->len == 0)
		ADD(content, axis_web_storage_text("no-results", none != NULL ? none : "Nothing here."));
	for (i = 0; i < work->units->len; i++) {
		const AxisMusicDiskUnit *unit = g_ptr_array_index(work->units, i);

		if (is_proposed(unit))
			g_string_append_printf(here, "%s%" G_GINT64_FORMAT, here->len > 0 ? "," : "", unit->id);
	}
	list = htmx_div_new();
	htmx_element_set_id(HTMX_ELEMENT(list), "disk-list");
	if (strcmp(work->place.show, "asked") == 0 && work->units->len > 0)
		ADD(list, axis_web_storage_text("help", "Axis applies your answer on its next pass, usually within a minute: it "
			"adds the album to Music with the folder's files as its songs. Nothing on disk changes either way."));
	if (here->len > 0)
		ADD(list, tick_form(request, work, here));
	for (i = 0; i < work->units->len; i++) {
		const AxisMusicDiskUnit *unit = g_ptr_array_index(work->units, i);

		ADD(list, unit_card(request, unit, &work->place, here->len > 0 ? work : NULL, unit->id == work->also, NULL));
	}
	if (here->len > 0)
		ADD(list, tick_row(request, work, "below"));
	ADD(content, list);
	if (work->total > DISK_PAGE) {
		guint pages = (guint)MIN((work->total + DISK_PAGE - 1) / DISK_PAGE, (gint64)AXIS_WEB_LIST_PAGE_MAX);
		HtmxNode *pager = axis_web_pager_new(work->place.page, pages, disk_page_href, (gpointer)work->place.show);

		if (pager != NULL)
			ADD(content, pager);
	}
	return axis_web_page_respond(request, "Music on disk", HTMX_NODE(content));
}

static HtmxResponse *
handle_disk(HtmxRequest *request, GHashTable *params, gpointer user_data)
{
	DiskWork *work = g_new0(DiskWork, 1);
	const gchar *at = axis_web_place_of(request);

	(void)params;
	place_read(request, FALSE, &work->place);
	work->unit_id = number_of(htmx_request_get_query_param(request, "unit"));
	work->place.one = work->unit_id > 0;
	if (at != NULL && g_str_has_prefix(at, "unit-"))
		work->also = number_of(at + strlen("unit-"));
	axis_music_web_disk_left_out(htmx_request_get_query_param(request, "left"), &work->left, &work->left_words);
	return axis_music_web_dispatch(user_data, request, disk_run, disk_done, work, disk_work_free);
}

/* Tick all or Untick all: the list with its boxes ticked, or none.  Nothing
 * is stored. */
static HtmxResponse *
handle_ticks(HtmxRequest *request, GHashTable *params, gpointer user_data)
{
	const gchar *tick = htmx_request_get_form_value(request, "tick");
	g_autoptr(GHashTable) ticks = NULL;
	DiskWork *work;

	(void)params;
	if (g_strcmp0(tick, "page") != 0 && g_strcmp0(tick, "every") != 0 && g_strcmp0(tick, "none") != 0)
		return axis_web_error_respond(request, 400, "Not ticked", "Choose what to tick on Music on disk.");
	if (!axis_music_web_disk_ticked(request, &ticks))
		return axis_web_error_respond(request, 400, "Not ticked", "Too many folders were ticked, or one is not a folder.");
	work = g_new0(DiskWork, 1);
	place_read(request, TRUE, &work->place);
	work->every = strcmp(tick, "every") == 0 || (strcmp(tick, "page") == 0 && g_strcmp0(htmx_request_get_form_value(
		request, "every"), "yes") == 0);
	work->all_here = strcmp(tick, "none") != 0;
	return axis_music_web_dispatch(user_data, request, disk_run, disk_done, work, disk_work_free);
}

/* ── An answer, or a search left to the job ─────────────────────── */

typedef struct
{
	gboolean   search;
	gboolean   found;	/* an album of a person's own search */
	gboolean   card;	/* asked for by htmx: the folder's card alone */
	Place      place;
	gint64     unit_id;
	gint64     title_id;
	gchar     *artist;
	gchar     *album;
	gchar     *user;
	GPtrArray *units;	/* the folder as it is after it, for its card */
	GError    *error;
} AnswerWork;

static void
answer_work_free(gpointer data)
{
	AnswerWork *work = data;

	g_free(work->artist);
	g_free(work->album);
	g_free(work->user);
	g_clear_pointer(&work->units, g_ptr_array_unref);
	g_clear_error(&work->error);
	g_free(work);
}

static void
answer_run(
	AxisMusic *self,
	gpointer   data
){
	AnswerWork *work = data;
	gint64 total;

	if (work->search)
		(void)axis_music_disk_search(self, work->unit_id, work->artist, work->album, work->user, &work->error);
	else if (!work->found || axis_music_disk_offer(self, work->unit_id, work->title_id, &work->error))
		(void)axis_music_disk_answer(self, work->unit_id, work->title_id, work->user, &work->error);
	if (work->card && (work->error == NULL || work->error->domain == AXIS_MUSIC_ERROR)) {
		g_autoptr(GError) local = NULL;

		if (!axis_music_disk_list(self, NULL, work->unit_id, 0, 0, 1, &work->units, &total, &local) &&
		    work->error == NULL)
			work->error = g_steal_pointer(&local);
	}
}

/* @part alone, for htmx. */
static HtmxResponse *
part_respond(HtmxNode *part)
{
	HtmxResponse *response = htmx_response_new();
	g_autofree gchar *markup = NULL;

	axis_web_table_apply_roles(part);
	markup = htmx_element_render(HTMX_ELEMENT(part));
	htmx_response_set_content(response, markup);
	htmx_response_set_content_type(response, "text/html; charset=utf-8");
	htmx_response_add_header(response, "Vary", "HX-Request, HX-History-Restore-Request");
	return response;
}

static HtmxResponse *
answer_done(
	AxisMusic   *self,
	HtmxRequest *request,
	gpointer     data
){
	AnswerWork *work = data;
	const AxisMusicDiskUnit *unit = work->units != NULL && work->units->len > 0 ? g_ptr_array_index(work->units, 0) :
		NULL;
	g_autofree gchar *location = NULL;
	g_autofree gchar *id = NULL;

	(void)self;
	if (work->error != NULL) {
		g_autofree gchar *message = NULL;
		guint status;

		if (work->error->domain != AXIS_MUSIC_ERROR)
			return axis_web_internal_error(request, work->error);
		message = sentence_of(work->error);
		status = work->error->code == AXIS_MUSIC_ERROR_NOT_FOUND ? 404 :
			work->error->code == AXIS_MUSIC_ERROR_INVALID ? 400 : 409;
		if (unit != NULL) {
			g_autoptr(HtmxNode) card = unit_card(request, unit, &work->place, NULL, FALSE, message);
			HtmxResponse *response = part_respond(card);

			htmx_response_set_status(response, status);
			return response;
		}
		return axis_web_error_respond(request, status, work->search ? "Not searched" : "Not saved", message);
	}
	if (work->search)
		axis_web_storage_audit(request, "music folder %" G_GINT64_FORMAT ": its album searched for", work->unit_id);
	else
		axis_web_storage_audit(request, "music folder %" G_GINT64_FORMAT ": answered %" G_GINT64_FORMAT, work->unit_id,
			work->title_id);
	if (unit != NULL) {
		g_autoptr(HtmxNode) card = unit_card(request, unit, &work->place, NULL, TRUE, NULL);

		return part_respond(card);
	}
	location = place_href(&work->place, work->unit_id);
	id = g_strdup_printf("unit-%" G_GINT64_FORMAT, work->unit_id);
	return axis_web_place_redirect(request, location, work->search ? "searching" : work->title_id > 0 ? "answered" :
		"none", work->place.one ? NULL : id);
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
	work->found = work->title_id > 0 && g_strcmp0(htmx_request_get_form_value(request, "found"), "yes") == 0;
	work->card = htmx_request_is_htmx(request);
	place_read(request, TRUE, &work->place);
	work->user = g_strdup(axis_web_request_get_username(request));
	return axis_music_web_dispatch(user_data, request, answer_run, answer_done, work, answer_work_free);
}

/* Whether @artist (nullable) and @album can be searched for. */
static gboolean
search_ok(
	const gchar *artist,
	const gchar *album
){
	return album != NULL && album[0] != '\0' && strlen(album) <= MAX_SEARCH && g_utf8_validate(album, -1, NULL) &&
		(artist == NULL || (strlen(artist) <= MAX_SEARCH && g_utf8_validate(artist, -1, NULL)));
}

#define SEARCH_WORDS "Enter the title of the album, and its artist if you know it, in at most 200 bytes each."

static HtmxResponse *
handle_search(HtmxRequest *request, GHashTable *params, gpointer user_data)
{
	AnswerWork *work;
	const gchar *artist = htmx_request_get_form_value(request, "artist");
	const gchar *album = htmx_request_get_form_value(request, "album");
	gint64 id = param_id(params);

	if (id <= 0)
		return axis_web_error_respond(request, 404, "Not found", "There is nothing at this address.");
	if (!search_ok(artist, album))
		return axis_web_error_respond(request, 400, "Not searched", SEARCH_WORDS);
	work = g_new0(AnswerWork, 1);
	work->search = TRUE;
	work->unit_id = id;
	work->card = htmx_request_is_htmx(request);
	place_read(request, TRUE, &work->place);
	work->artist = artist != NULL && artist[0] != '\0' ? g_strdup(artist) : NULL;
	work->album = g_strdup(album);
	work->user = g_strdup(axis_web_request_get_username(request));
	return axis_music_web_dispatch(user_data, request, answer_run, answer_done, work, answer_work_free);
}

/* ── The search in a folder's card ──────────────────────────────── */

typedef struct
{
	Place                  place;
	gint64                 unit_id;
	gboolean               results;	/* what the words find, not the field */
	gboolean               look;	/* the line's own look for the outcome, or Try again */
	gchar                 *artist;	/* "" for none */
	gchar                 *album;	/* (nullable) */
	gchar                 *words;	/* both, as MusicBrainz is asked */
	AxisMetaMusicAskHow    how;
	AxisMetaMusicAsk      *ask;
	AxisMetaMusicAskState  state;
	GPtrArray             *stored;	/* AxisMetaTitle, while there is no answer */
	GPtrArray             *units;
	GError                *error;
} FindWork;

static void
find_work_free(gpointer data)
{
	FindWork *work = data;

	g_free(work->artist);
	g_free(work->album);
	g_free(work->words);
	axis_meta_music_ask_unref(work->ask);
	g_clear_pointer(&work->stored, g_ptr_array_unref);
	g_clear_pointer(&work->units, g_ptr_array_unref);
	g_clear_error(&work->error);
	g_free(work);
}

static void
find_run(
	AxisMusic *self,
	gpointer   data
){
	FindWork *work = data;
	gint64 total;

	if (!work->results) {
		(void)axis_music_disk_list(self, NULL, work->unit_id, 0, 0, 1, &work->units, &total, &work->error);
		return;
	}
	if (work->words == NULL || axis_music_provider(self) == NULL)
		return;
	work->ask = axis_meta_music_ask(self->meta, AXIS_META_MUSIC_ASK_ALBUMS, work->words, work->how, 0, &work->state);
	/* What Axis has stored of that title, until the answer comes. */
	if (!work->look && work->state != AXIS_META_MUSIC_ASK_FOUND)
		(void)axis_meta_music_find_stored_albums(self->meta, work->album, 10, &work->stored, &work->error);
}

/* The albums found, each with its button. */
static HtmxNode *
found_part(
	HtmxRequest    *request,
	const FindWork *work
){
	static const AxisWebColumn columns[] = {
		{ "Album", AXIS_WEB_COL_NAME },
		{ "Type", AXIS_WEB_COL_TEXT },
		{ "Use", AXIS_WEB_COL_ACTIONS },
		{ NULL, 0 }
	};
	const gboolean came = work->ask != NULL && work->state == AXIS_META_MUSIC_ASK_FOUND;
	const GPtrArray *titles = came ? work->ask->answer.titles : work->stored;
	g_autofree gchar *id = g_strdup_printf("unit-%" G_GINT64_FORMAT "-found", work->unit_id);
	HtmxDiv *part = htmx_div_new();
	HtmxTbody *body;
	HtmxNode *table;
	guint n = 0;
	guint i;

	htmx_element_set_id(HTMX_ELEMENT(part), id);
	body = htmx_tbody_new();
	for (i = 0; titles != NULL && i < titles->len; i++) {
		const AxisMetaTitle *title = g_ptr_array_index(titles, i);
		g_autofree gchar *by = title->album != NULL ? axis_meta_music_credit_line(title->album->credits) : NULL;
		g_autofree gchar *kind = NULL;
		g_autoptr(GString) more = g_string_new(NULL);
		AxisWebActionRow *row;
		HtmxTr *line;
		HtmxTd *cell;
		HtmxBdi *name;
		HtmxNode *form;
		g_autofree gchar *action = g_strdup_printf("/music/on-disk/%" G_GINT64_FORMAT "/answer", work->unit_id);
		g_autofree gchar *target = g_strdup_printf("#unit-%" G_GINT64_FORMAT, work->unit_id);
		g_autofree gchar *value = g_strdup_printf("%" G_GINT64_FORMAT, title->id);

		if (title->id <= 0)
			continue;
		n++;
		line = htmx_tr_new();
		cell = htmx_td_new();
		name = htmx_bdi_new();
		htmx_node_set_text_content(HTMX_NODE(name), title->title);
		ADD(cell, name);
		if (by != NULL)
			g_string_append_printf(more, " by %s", by);
		if (title->album != NULL && title->album->disambiguation != NULL)
			g_string_append_printf(more, " (%s)", title->album->disambiguation);
		if (more->len > 0) {
			HtmxSpan *said = htmx_span_new();

			htmx_element_add_class(HTMX_ELEMENT(said), "help");
			htmx_node_set_text_content(HTMX_NODE(said), more->str);
			ADD(cell, said);
		}
		ADD(line, cell);
		kind = g_strdup(axis_meta_music_type_words(title->album != NULL ? title->album->primary_type : NULL,
			title->album != NULL ? title->album->secondary_types : NULL));
		if (title->year > 0) {
			gchar *dated = g_strdup_printf("%s, %d", kind, title->year);

			g_free(kind);
			kind = dated;
		}
		ADD(line, htmx_td_new_with_text(kind));
		cell = htmx_td_new();
		row = axis_web_action_row_new(request);
		form = axis_web_action_row_post(row, AXIS_WEB_ACTION_PLAIN, action, "Use this album");
		ADD(form, axis_web_auth_hidden("title", value));
		ADD(form, axis_web_auth_hidden("found", "yes"));
		place_fields(form, &work->place);
		in_place(form, "hx-post", action, target);
		ADD(cell, axis_web_action_row_end(row));
		ADD(line, cell);
		ADD(body, line);
	}
	if (n == 0) {
		g_object_unref(body);
		if (came)
			ADD(part, axis_web_storage_text("no-results", "MusicBrainz has no album of that name. Check the spelling, or "
				"leave the artist out."));
		return HTMX_NODE(part);
	}
	if (!came)
		ADD(part, axis_web_storage_text("help", "Axis has stored these albums already:"));
	table = axis_web_table_new("disk-found", columns);
	ADD(table, body);
	ADD(part, table);
	axis_web_table_apply_roles(HTMX_NODE(part));
	return HTMX_NODE(part);
}

static HtmxResponse *
find_done(
	AxisMusic   *self,
	HtmxRequest *request,
	gpointer     data
){
	FindWork *work = data;
	g_autofree gchar *path = g_strdup_printf("/music/on-disk/%" G_GINT64_FORMAT "/results", work->unit_id);
	g_autofree gchar *search = g_strdup_printf("/music/on-disk/%" G_GINT64_FORMAT "/search", work->unit_id);
	g_autofree gchar *results_id = g_strdup_printf("unit-%" G_GINT64_FORMAT "-results", work->unit_id);

	if (work->error != NULL)
		return axis_web_internal_error(request, work->error);
	if (work->results) {
		g_autofree gchar *line_id = g_strdup_printf("unit-%" G_GINT64_FORMAT "-ask", work->unit_id);
		g_autofree gchar *page = g_strdup_printf("%u", work->place.page);
		const gchar *const fields[] = { "artist", work->artist, "album", work->album != NULL ? work->album : "", "show",
			work->place.show, "page", page, "one", work->place.one ? "yes" : "no", NULL };
		const AxisWebMusicAskPart line = { line_id, "albums", path, search, fields, NULL };
		g_autoptr(HtmxNode) part = NULL;

		if (work->words != NULL && work->look) {
			if (work->ask != NULL && axis_web_music_ask_seen(request, work->state))
				return axis_web_music_ask_respond(NULL, NULL);
			return axis_web_music_ask_respond(axis_web_music_ask_line(&line, work->ask, work->state), work->ask != NULL &&
				work->state == AXIS_META_MUSIC_ASK_FOUND ? found_part(request, work) : NULL);
		}
		part = HTMX_NODE(htmx_div_new());
		htmx_element_set_id(HTMX_ELEMENT(part), results_id);
		if (work->words == NULL || axis_music_provider(self) == NULL) {
			ADD(part, axis_web_storage_text("notice notice-warning", work->words == NULL ? SEARCH_WORDS :
				"No provider of music details is set up, so nothing can be found."));
			return part_respond(part);
		}
		ADD(part, axis_web_music_ask_line(&line, work->ask, work->state));
		ADD(part, found_part(request, work));
		return part_respond(part);
	}
	if (work->units == NULL || work->units->len == 0)
		return axis_web_error_respond(request, 404, "Not found", "Music on disk has no such folder. A scan may have found "
			"that it is gone.");
	{
		const AxisMusicDiskUnit *unit = g_ptr_array_index(work->units, 0);
		const gboolean card = htmx_request_is_htmx(request);
		g_autoptr(HtmxNode) part = search_part(unit->id);
		g_autoptr(HtmxDiv) content = NULL;
		AxisWebActionRow *row = axis_web_action_row_new(request);
		g_autofree gchar *artist_id = g_strdup_printf("disk-%" G_GINT64_FORMAT "-artist", unit->id);
		g_autofree gchar *album_id = g_strdup_printf("disk-%" G_GINT64_FORMAT "-album", unit->id);
		g_autofree gchar *target = g_strdup_printf("#%s", results_id);
		g_autofree gchar *back = place_href(&work->place, unit->id);
		g_autofree gchar *place = g_strdup_printf("%s#unit-%" G_GINT64_FORMAT, back, unit->id);
		const gchar *artist = unit->read_artist != NULL ? unit->read_artist : unit->name_artist;
		const gchar *album = unit->read_album != NULL ? unit->read_album : unit->name_album;
		HtmxNode *form = axis_web_auth_post_form(request, search);
		HtmxNode *close;

		htmx_element_add_class(HTMX_ELEMENT(part), "disk-search");
		ADD(form, axis_web_storage_text_field(artist_id, "Artist", "artist", artist != NULL ? artist : "", NULL, NULL));
		ADD(form, axis_web_storage_text_field(album_id, "Album", "album", album != NULL ? album : "", NULL, card ? NULL :
			"Axis looks the album up at MusicBrainz on its next pass, ahead of the other folders, and compares what it "
			"finds with this folder's files. If nothing fits clearly, it asks you again."));
		place_fields(form, &work->place);
		/* (In a card what it finds is shown there; the token stays out of the
		 * address.) */
		if (card) {
			in_place(form, "hx-get", path, target);
			htmx_element_set_attribute(HTMX_ELEMENT(form), "hx-params", "artist,album,show,page,one");
		}
		axis_web_action_row_add(row, card ? AXIS_WEB_ACTION_PLAIN : AXIS_WEB_ACTION_MAIN, axis_web_auth_button(card ? "Search" :
			"Search for the album", card ? NULL : axis_web_action_class(AXIS_WEB_ACTION_MAIN)));
		close = axis_web_action_link_new(AXIS_WEB_ACTION_PLAIN, work->place.one ? back : place, card ? "Close" :
			"Go back to the folder");
		if (card) {
			g_autofree gchar *shut = g_strdup_printf("%s?close=1", search);
			g_autofree gchar *whole = g_strdup_printf("#unit-%" G_GINT64_FORMAT "-search", unit->id);

			in_place(close, "hx-get", shut, whole);
		}
		axis_web_action_row_add(row, AXIS_WEB_ACTION_PLAIN, close);
		ADD(form, axis_web_action_row_end(row));
		ADD(part, form);
		if (card) {
			HtmxDiv *results = htmx_div_new();

			htmx_element_set_id(HTMX_ELEMENT(results), results_id);
			ADD(part, results);
			return part_respond(part);
		}
		content = htmx_div_new();
		ADD(content, heading(1, "Search for the album"));
		ADD(content, axis_web_storage_text(NULL, unit->shown != NULL ? unit->shown : "A folder"));
		ADD(content, g_steal_pointer(&part));
		return axis_web_page_respond(request, "Search for the album", HTMX_NODE(content));
	}
}

static HtmxResponse *
start_find(
	HtmxRequest *request,
	GHashTable  *params,
	gpointer     user_data,
	gboolean     results
){
	FindWork *work;
	const gchar *artist = htmx_request_get_query_param(request, "artist");
	const gchar *album = htmx_request_get_query_param(request, "album");
	gint64 id = param_id(params);

	if (id <= 0)
		return axis_web_error_respond(request, 404, "Not found", "There is nothing at this address.");
	if (!results && htmx_request_is_htmx(request) && g_strcmp0(htmx_request_get_query_param(request, "close"), "1") ==
	    0) {
		g_autoptr(HtmxNode) shut = search_part(id);

		return part_respond(shut);
	}
	work = g_new0(FindWork, 1);
	work->unit_id = id;
	work->results = results;
	place_read(request, FALSE, &work->place);
	if (results && search_ok(artist, album)) {
		g_autofree gchar *by = axis_meta_query_clean(artist);
		g_autofree gchar *what = axis_meta_query_clean(album);
		g_autofree gchar *both = by != NULL && what != NULL ? g_strdup_printf("%s - %s", by, what) : g_strdup(what);

		work->artist = g_strdup(artist != NULL ? artist : "");
		work->album = g_strdup(album);
		if (both != NULL && strlen(both) <= MAX_SEARCH)
			work->words = g_steal_pointer(&both);
	}
	work->look = htmx_request_get_query_param(request, "seen") != NULL ||
		htmx_request_get_query_param(request, "again") != NULL;
	work->how = axis_web_music_ask_how(request, work->look);
	return axis_music_web_dispatch(user_data, request, find_run, find_done, work, find_work_free);
}

static HtmxResponse *
handle_find(HtmxRequest *request, GHashTable *params, gpointer user_data)
{
	return start_find(request, params, user_data, FALSE);
}

static HtmxResponse *
handle_results(HtmxRequest *request, GHashTable *params, gpointer user_data)
{
	return start_find(request, params, user_data, TRUE);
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

	htmx_element_add_class(HTMX_ELEMENT(list), "tabs");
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
	axis_web_route_full(web, HTMX_METHOD_GET, "/music/on-disk/:id/search", AXIS_WEB_ROUTE_ADMIN, handle_find, self);
	axis_web_route_full(web, HTMX_METHOD_GET, "/music/on-disk/:id/results", AXIS_WEB_ROUTE_ADMIN, handle_results, self);
	axis_web_route_full(web, HTMX_METHOD_POST, "/music/on-disk/ticks", AXIS_WEB_ROUTE_ADMIN, handle_ticks, self);
	axis_web_route_full(web, HTMX_METHOD_GET, "/music/missing", AXIS_WEB_ROUTE_DEFAULT, handle_missing, self);
	axis_web_route_full(web, HTMX_METHOD_POST, "/music/missing/get", AXIS_WEB_ROUTE_ADMIN, handle_missing_get, self);
}
