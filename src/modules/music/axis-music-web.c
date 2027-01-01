/*
 * axis-music-web.c - the Music module's pages
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 *   GET  /music                      every album Axis manages, with its state
 *   GET  /music/wanted               the albums Axis is to get, each with why
 *   GET  /music/artists              the artists that have albums in Axis
 *   GET  /music/history              what Axis did for albums
 *   GET  /music/add?q=               find an artist or an album, and add the
 *                                    album (administrators)
 *   GET  /music/add/results?q=&part= its artists or its albums, which htmx
 *                                    looks for while MusicBrainz is asked
 *                                    (administrators)
 *   GET  /music/albums/:id           an album: its cover, state and why, its
 *                                    releases and songs, settings, history
 *   GET  /music/albums/:id/remove    what removing it does, and the button
 *                                    (administrators)
 *   GET  /music/albums/:id/fetching  the part of its page that htmx asks for
 *                                    while its releases are got
 *   GET  /music/artists/:id          an artist (meta_music_artist) and its
 *                                    albums by type, the ones to add ticked
 *   GET  /music/artists/:id/fetching the part of its page that htmx asks for
 *                                    while its list is asked for
 *                                    (administrators)
 *   GET  /music/profiles             the format profiles (administrators)
 *   GET  /music/settings             Music settings: how albums are named,
 *                                    new albums' profile, and MusicBrainz
 *                                    (administrators)
 *   POST /music/albums               add an album (title=, profile=, root=)
 *   POST /music/albums/:id/edit      its profile and folder
 *   POST /music/albums/:id/switch    its switch (on=yes, or off)
 *   POST /music/albums/:id/release   the release a person chose (release=,
 *                                    0 for none; confirm=yes and songs= from
 *                                    the page that asks, when it would leave
 *                                    the album with fewer of its songs)
 *   POST /music/albums/:id/remove    stop managing it (confirm=yes)
 *   POST /music/albums/:id/fetch     Try again: its releases asked for now
 *   POST /music/artists/:id/add      add the ticked albums of that artist
 *                                    (album-<id>=yes)
 *   POST /music/artists/:id/ticks    its page again with one type's albums all
 *                                    ticked or unticked (tick=<type>-all or
 *                                    <type>-none), the other boxes as sent
 *   POST /music/artists/:id/fetch    Try again: its list asked for now
 *   GET/POST /music/artists/:id/follow, /stop, /stop-and-remove
 *                                    following an artist (stage 5), below
 *   POST /music/settings             naming=, profile=, contact=; tags_form=
 *                                    and tags=; keep_form=, keep_<group>=
 *                                    and room_share= (Fix tags, whose switch
 *                                    is in axis-music-web-fix.c)
 *   POST /music/profiles/:id         a profile's wait (wait=, days) and the
 *                                    words it refuses (words=, one a line)
 *
 * Music on disk and Missing songs are in axis-music-web-disk.c; Remove and
 * recycle its files (/music/albums/:id/remove-files), the second button of
 * Remove's page, in axis-music-remove.c.
 *
 * Anyone logged in sees the albums and their states; every action is an
 * administrator's (AXIS_WEB_ROUTE_ADMIN and the shell's CSRF check), and is
 * recorded in the album's history with the user.  Only an administrator's
 * pages ask MusicBrainz anything: an artist's or an album's page that a
 * person who is not an administrator opens shows what is stored.  An
 * album's releases are got by a job, after the page that added it or found
 * them never fetched answered; an ask that failed is not made again on a
 * visit for a while (AXIS_MUSIC_RETRY_WAIT_S).  A search is asked behind the
 * page (meta/axis-meta-music-ask.h), which shows what is stored at once; an
 * artist's list is looked up on a thread of its own (axis-music-lookup.c),
 * which its page waits for a few seconds only.  An address whose id is not
 * one is not found.  While the module is off the shell answers 404 for all
 * of these.  No page has a script of its own.
 */

#include "modules/music/axis-music-private.h"
#include "modules/music/axis-music-soulseek.h"

#include <stdio.h>
#include <string.h>

#include "acquire/axis-acquire-ready.h"
#include "core/axis-error.h"
#include "library/axis-library-name.h"
#include "modules/music/axis-music-assign.h"
#include "modules/music/axis-music-format.h"
#include "modules/music/axis-music-move.h"
#include "quality/axis-quality.h"
#include "web/axis-web-action-row.h"
#include "web/axis-web-manual.h"
#include "web/axis-web-attention.h"
#include "web/axis-web-back.h"
#include "web/axis-web-auth-private.h"
#include "web/axis-web-browser-private.h"
#include "web/axis-web-imports-private.h"
#include "web/axis-web-private.h"
#include "web/axis-web-meta-private.h"
#include "web/axis-web-music-ask.h"
#include "web/axis-web-place.h"
#include "web/axis-web-renames.h"
#include "web/axis-web-storage-private.h"
#include "web/axis-web-table.h"
#include "web/axis-web-text.h"
#include "web/axis-web-titles.h"

#define ADD axis_web_storage_add

/* Events on a page of the history, and on an album's page. */
#define HISTORY_PAGE      50
#define ALBUM_HISTORY     20

/* Albums on a page of a list. */
#define LIST_PAGE         60

/* The most artists and albums of Axis's own that Add music shows. */
#define ADD_STORED_ARTISTS 20
#define ADD_STORED_ALBUMS  30

/* The longest search taken. */
#define MAX_QUERY_BYTES   AXIS_META_MUSIC_QUERY_MAX_BYTES

/* The most albums one "Add these albums" adds: more than one artist's
 * list of albums has (the largest, of a prolific artist, holds a few
 * hundred), and few enough that their one transaction is short. */
#define MAX_PICKS         500

/* A notice that MusicBrainz's answers cannot be read only after this many
 * in a row, as for the books' providers. */
#define UNREADABLE_NOTICE_RUNS  3
#define UNREADABLE_NOTICE_CHARS 120

/* ── Work off the main loop ─────────────────────────────────────── */

typedef struct
{
	AxisMusic          *owner;
	AxisMusicWorkFunc   work;
	AxisMusicDoneFunc   done;
	HtmxRequest        *request;
	HtmxResponse       *deferred;
	gpointer            data;
	GDestroyNotify      free_data;
} Task;

static void
task_thread(
	GTask        *gtask,
	gpointer      source,
	gpointer      task_data,
	GCancellable *cancellable
){
	Task *task = task_data;

	task->work(task->owner, task->data);
	g_task_return_boolean(gtask, TRUE);
}

static void
task_finished(
	GObject      *source,
	GAsyncResult *result,
	gpointer      user_data
){
	Task *task = user_data;
	HtmxResponse *response;

	task->owner->pending--;
	response = task->done(task->owner, task->request, task->data);
	if (task->deferred != NULL)
		htmx_response_complete(task->deferred, response);
	if (response != NULL)
		g_object_unref(response);
	if (task->free_data != NULL)
		task->free_data(task->data);
	g_clear_object(&task->request);
	g_clear_object(&task->deferred);
	axis_music_unref(task->owner);
	g_free(task);
}

HtmxResponse *
axis_music_web_dispatch(
	AxisMusic          *self,
	HtmxRequest        *request,
	AxisMusicWorkFunc   work,
	AxisMusicDoneFunc   done,
	gpointer            data,
	GDestroyNotify      free_data
){
	HtmxResponse *returned;
	GTask *gtask;
	Task *task;

	if (self->stopping || self->pending >= AXIS_MUSIC_MAX_PENDING) {
		if (free_data != NULL)
			free_data(data);
		returned = axis_web_error_respond(request, 503, "Busy", "The server is busy. Try again in a few seconds.");
		htmx_response_add_header(returned, "Retry-After", "5");
		return returned;
	}
	task = g_new0(Task, 1);
	task->owner = axis_music_ref(self);
	task->work = work;
	task->done = done;
	task->data = data;
	task->free_data = free_data;
	task->request = g_object_ref(request);
	task->deferred = htmx_response_new_deferred();
	returned = g_object_ref(task->deferred);
	self->pending++;
	gtask = g_task_new(NULL, NULL, task_finished, task);
	g_task_set_task_data(gtask, task, NULL);
	g_task_run_in_thread(gtask, task_thread);
	g_object_unref(gtask);
	return returned;
}

/* ── Pieces ─────────────────────────────────────────────────────── */

static HtmxNode *
text_node(
	HtmxNode    *node,
	const gchar *css,
	const gchar *text
){
	if (css != NULL)
		htmx_element_add_class(HTMX_ELEMENT(node), css);
	htmx_node_set_text_content(node, text);
	return node;
}

static HtmxNode *
heading(
	guint        level,
	const gchar *text
){
	HtmxNode *node = level == 1 ? HTMX_NODE(htmx_h1_new()) : HTMX_NODE(htmx_h2_new());

	htmx_node_set_text_content(node, text);
	return node;
}

static HtmxNode *
card_new(const gchar *title)
{
	return axis_web_storage_card(title);
}

static HtmxNode *
state_badge(AxisAlbumState state)
{
	const gchar *css = NULL;

	switch (state) {
	case AXIS_ALBUM_WANTED:
		css = "badge-warn";
		break;
	case AXIS_ALBUM_NOT_OUT_YET:
	case AXIS_ALBUM_QUEUED:
	case AXIS_ALBUM_TO_IMPORT:
	case AXIS_ALBUM_WAITING:
		css = "badge-note";
		break;
	case AXIS_ALBUM_SEARCHING:
	case AXIS_ALBUM_DOWNLOADING:
		css = "badge-running";
		break;
	case AXIS_ALBUM_IN_LIBRARY:
	case AXIS_ALBUM_PARTLY:
		css = "badge-succeeded";
		break;
	case AXIS_ALBUM_ATTENTION:
		css = "badge-failed";
		break;
	default:
		break;
	}
	return axis_web_browser_badge(axis_album_state_label(state), css);
}

static gchar *
album_href(gint64 id)
{
	return g_strdup_printf("/music/albums/%" G_GINT64_FORMAT, id);
}

static gchar *
artist_href(gint64 id)
{
	return g_strdup_printf("/music/artists/%" G_GINT64_FORMAT, id);
}

/* The state of an album that Axis manages, for the corner of a cover: a mark
 * as a movie's, and the way to the album's page. */
static HtmxNode *
state_mark_link(const AxisAlbumFacts *album)
{
	AxisAlbumState state = axis_album_derive(album, NULL);
	g_autofree gchar *href = album_href(album->id);
	g_autofree gchar *css = g_strdup_printf("film-mark-%s", axis_album_state_name(state));
	g_autofree gchar *words = g_strdup_printf("%s in Music, %s: open it", album->title, axis_album_state_label(state));
	HtmxA *mark = htmx_a_new_with_href(href);

	htmx_element_add_class(HTMX_ELEMENT(mark), "film-mark");
	htmx_element_add_class(HTMX_ELEMENT(mark), css);
	htmx_element_set_attribute(HTMX_ELEMENT(mark), "aria-label", words);
	htmx_node_set_text_content(HTMX_NODE(mark), axis_album_state_label(state));
	return HTMX_NODE(mark);
}

/* A whole number of a form or a query (1 to 18 digits); 0 for none. */
static gint64
number_of(const gchar *text)
{
	guint64 value = 0;

	if (text == NULL || text[0] == '\0' || strlen(text) > 18 ||
	    !g_ascii_string_to_unsigned(text, 10, 1, G_MAXINT64, &value, NULL))
		return 0;
	return (gint64)value;
}

/* The whole number, 0 or more, that a form says; G_MAXINT64 when it says
 * none. */
static gint64
count_said(const gchar *text)
{
	guint64 value = 0;

	if (text == NULL || strlen(text) > 18 || !g_ascii_string_to_unsigned(text, 10, 0, G_MAXINT64, &value, NULL))
		return G_MAXINT64;
	return (gint64)value;
}

static gint64
param_id(GHashTable *params)
{
	return number_of(params != NULL ? g_hash_table_lookup(params, "id") : NULL);
}

/* Text, a link, text: one line of running words. */
static HtmxNode *
words_with_link(
	HtmxNode    *node,
	const gchar *before,
	const gchar *href,
	const gchar *label,
	const gchar *after
){
	if (before != NULL)
		ADD(node, text_node(HTMX_NODE(htmx_span_new()), NULL, before));
	ADD(node, axis_web_browser_link(href, label));
	if (after != NULL)
		ADD(node, text_node(HTMX_NODE(htmx_span_new()), NULL, after));
	return node;
}

/* A link to another site, in a tab of its own. */
static HtmxNode *
outside_link(
	const gchar *href,
	const gchar *label
){
	HtmxA *link = htmx_a_new_with_href(href);

	htmx_node_set_text_content(HTMX_NODE(link), label);
	htmx_a_set_target(link, "_blank");
	htmx_a_set_rel(link, "noreferrer noopener");
	return HTMX_NODE(link);
}

/* A select of the profiles, @chosen marked (0: the first). */
static HtmxNode *
profile_field(
	const GPtrArray *profiles,
	gint64           chosen,
	const gchar     *id
){
	HtmxDiv *field = htmx_div_new();
	HtmxLabel *label = htmx_label_new_for(id);
	HtmxSelect *select = htmx_select_new_with_name("profile");
	guint i;

	htmx_element_add_class(HTMX_ELEMENT(field), "field");
	htmx_node_set_text_content(HTMX_NODE(label), "Format profile");
	ADD(field, label);
	htmx_element_set_id(HTMX_ELEMENT(select), id);
	for (i = 0; profiles != NULL && i < profiles->len; i++) {
		const AxisMusicProfile *profile = g_ptr_array_index(profiles, i);
		g_autofree gchar *value = g_strdup_printf("%" G_GINT64_FORMAT, profile->id);
		HtmxOption *option = htmx_option_new_with_value(value, profile->name);

		if (profile->id == chosen || (chosen == 0 && i == 0))
			htmx_option_set_selected(option, TRUE);
		ADD(select, option);
	}
	ADD(field, select);
	return HTMX_NODE(field);
}

/* What to do when no library folder for Music exists, with Storage a link
 * to the address of the dashboard's checklist item.  Only an
 * administrator's forms have it. */
static HtmxNode *
no_folder_help(void)
{
	HtmxNode *line = HTMX_NODE(htmx_p_new());

	htmx_element_add_class(HTMX_ELEMENT(line), "help");
	return words_with_link(line, "There is no library folder for Music yet. An album can wait without one. Before "
		"Axis gets music, open ", axis_ready_item_href(AXIS_READY_MUSIC_ROOT), "Storage", ", open a disk, and add a "
		"library folder whose \"What it holds\" is Music.");
}

/* A select of the library folders for Music, with "None yet"; @chosen
 * marked (-1: the only folder when there is one, else none). */
static HtmxNode *
folder_field(
	const GPtrArray *folders,
	gint64           chosen,
	const gchar     *id
){
	HtmxDiv *field = htmx_div_new();
	HtmxLabel *label = htmx_label_new_for(id);
	HtmxSelect *select = htmx_select_new_with_name("root");
	HtmxOption *none = htmx_option_new_with_value("0", "None yet");
	guint n = folders != NULL ? folders->len : 0;
	guint i;

	htmx_element_add_class(HTMX_ELEMENT(field), "field");
	htmx_node_set_text_content(HTMX_NODE(label), "Library folder");
	ADD(field, label);
	htmx_element_set_id(HTMX_ELEMENT(select), id);
	if (chosen == 0 || (chosen < 0 && n != 1))
		htmx_option_set_selected(none, TRUE);
	ADD(select, none);
	for (i = 0; i < n; i++) {
		const AxisMusicFolder *folder = g_ptr_array_index(folders, i);
		g_autofree gchar *value = g_strdup_printf("%" G_GINT64_FORMAT, folder->id);
		HtmxOption *option = htmx_option_new_with_value(value, folder->label);

		if (folder->id == chosen || (chosen < 0 && n == 1))
			htmx_option_set_selected(option, TRUE);
		ADD(select, option);
	}
	ADD(field, select);
	if (n == 0)
		ADD(field, no_folder_help());
	return HTMX_NODE(field);
}

static HtmxNode *
submit_button(
	const gchar *label,
	const gchar *css
){
	HtmxButton *button = htmx_button_new_submit();

	htmx_node_set_text_content(HTMX_NODE(button), label);
	if (css != NULL)
		htmx_element_add_class(HTMX_ELEMENT(button), css);
	return HTMX_NODE(button);
}

static HtmxForm *
post_form(
	HtmxRequest *request,
	const gchar *action
){
	HtmxForm *form = htmx_form_new();
	HtmxNode *csrf = axis_web_csrf_field(request);

	htmx_element_set_attribute(HTMX_ELEMENT(form), "method", "post");
	htmx_element_set_attribute(HTMX_ELEMENT(form), "action", action);
	if (csrf != NULL)
		ADD(form, csrf);
	return form;
}

static HtmxNode *
hidden(
	const gchar *name,
	const gchar *value
){
	HtmxInput *input = htmx_input_new(HTMX_INPUT_HIDDEN);

	htmx_input_set_name(input, name);
	htmx_input_set_value(input, value);
	return HTMX_NODE(input);
}

/* The notice a page shows after an action came back to it; @said (nullable) is
 * what the album's history says of the release chosen last, or dropped. */
static HtmxNode *
done_notice(
	HtmxRequest *request,
	const gchar *said
){
	const gchar *done = htmx_request_get_query_param(request, "done");
	const gchar *text = NULL;

	if (g_strcmp0(done, "added") == 0)
		text = "Added to Music. Its state below says where it stands.";
	else if (g_strcmp0(done, "asking") == 0)
		text = "Axis is asking MusicBrainz again.";
	else if (g_strcmp0(done, "added-many") == 0)
		text = "The albums you left ticked are in Music now; their states below say where they stand.";
	else if (g_strcmp0(done, "followed") == 0)
		text = "Followed. Axis reads this artist's albums once a day, in the background, and adds the new ones of the "
			"types you chose. Its History says what it did.";
	else if (g_strcmp0(done, "unfollowed") == 0)
		text = "No longer followed. The albums the follow added stay in Music; no file was touched.";
	else if (g_strcmp0(done, "unfollowed-removed") == 0)
		text = "No longer followed. The albums the follow added that had no file were removed; no file was touched.";
	else if (g_strcmp0(done, "saved") == 0)
		text = "Saved.";
	else if (g_strcmp0(done, "switched-on") == 0)
		text = "Axis is to get this album.";
	else if (g_strcmp0(done, "switched-off") == 0)
		text = "Axis does not look for this album any more.";
	else if (g_strcmp0(done, "release") == 0)
		text = said != NULL ? said : "Saved: the album's songs are counted against the release marked below.";
	else if (g_strcmp0(done, "removed") == 0)
		text = "Removed: Axis does not manage that album any more. Its history keeps its name.";
	else if (g_strcmp0(done, "removed-recycled") == 0)
		text = "Removed with its files: Axis does not manage that album any more, and the files it had linked to the "
			"album's songs are in the recycle folder of their disk. Its history keeps its name, and says how many "
			"went.";
	else if (g_strcmp0(done, "removed-deleted") == 0)
		text = "Removed with its files: Axis does not manage that album any more. The recycle folder keeps nothing now, "
			"so the files Axis had linked to the album's songs are deleted for good at its next cleanup. Its history "
			"keeps its name, and says how many went.";
	else if (g_strcmp0(done, "search-queued") == 0)
		text = "Axis is searching the indexers for this album. The Search card below shows what they answered.";
	else if (g_strcmp0(done, "search-in-hand") == 0)
		text = "A search of this album is queued or running already: nothing new was asked.";
	else if (g_strcmp0(done, "search-recent") == 0)
		text = "This album was searched a moment ago: the Search card below shows what the indexers answered.";
	else if (g_strcmp0(done, "unblocked") == 0)
		text = "Taken off the blocklist: a search may take that release again. Nothing was downloaded by that "
			"alone.";
	else if (g_strcmp0(done, "filing") == 0)
		text = "Axis is filing the songs of that download that the album lacks. The History card below says when it "
			"is done.";
	else if (g_strcmp0(done, "retrying") == 0)
		text = "Axis is trying that download's import again. The History card below says how it ends.";
	return text != NULL ? axis_web_storage_text("notice notice-ok", text) : NULL;
}

/* "Details from MusicBrainz", linking to the entity's page there, and the
 * Cover Art Archive when a cover is shown: as their terms ask. */
static HtmxNode *
music_attribution(
	const gchar *type,
	const gchar *mbid,
	gboolean     cover
){
	g_autofree gchar *page = mbid != NULL ? axis_meta_musicbrainz_page_url(type, mbid) : NULL;
	HtmxP *line = htmx_p_new();

	htmx_element_add_class(HTMX_ELEMENT(line), "help");
	htmx_element_add_class(HTMX_ELEMENT(line), "attribution");
	ADD(line, text_node(HTMX_NODE(htmx_span_new()), NULL, "Details from "));
	ADD(line, outside_link(page != NULL ? page : AXIS_META_MUSICBRAINZ_ATTRIBUTION_URL, "MusicBrainz"));
	if (cover) {
		ADD(line, text_node(HTMX_NODE(htmx_span_new()), NULL, "; the cover from the "));
		ADD(line, outside_link(AXIS_META_COVERART_URL, "Cover Art Archive"));
	}
	ADD(line, text_node(HTMX_NODE(htmx_span_new()), NULL, "."));
	return HTMX_NODE(line);
}

/* "April 12, 2019", "April 2019", "2019"; %NULL for none. */
static gchar *
date_words(
	const gchar           *date,
	AxisMetaDatePrecision  precision
){
	static const gchar *const months[] = {
		"January", "February", "March", "April", "May", "June", "July", "August", "September", "October",
		"November", "December"
	};
	guint year;
	guint month;
	guint day;

	if (date == NULL || sscanf(date, "%4u-%2u-%2u", &year, &month, &day) != 3 || month < 1 || month > 12)
		return NULL;
	if (precision == AXIS_META_DATE_YEAR)
		return g_strdup_printf("%u", year);
	if (precision == AXIS_META_DATE_MONTH)
		return g_strdup_printf("%s %u", months[month - 1], year);
	return g_strdup_printf("%s %u, %u", months[month - 1], day, year);
}

/* "3:45", "1:02:03"; "" for unknown. */
static gchar *
length_words(gint64 ms)
{
	gint64 s = (ms + 500) / 1000;

	if (ms <= 0)
		return g_strdup("");
	if (s >= 3600)
		return g_strdup_printf("%" G_GINT64_FORMAT ":%02d:%02d", s / 3600, (gint)(s / 60 % 60), (gint)(s % 60));
	return g_strdup_printf("%" G_GINT64_FORMAT ":%02d", s / 60, (gint)(s % 60));
}

/* "Album", "EP", "Live album, 2022": an album's kind for a line, in the
 * words the header's search uses too. */
static const gchar *
type_words(
	const gchar     *primary,
	const GPtrArray *secondary
){
	return axis_meta_music_type_words(primary, secondary);
}

/* ── The lists ──────────────────────────────────────────────────── */

typedef struct
{
	gboolean    wanted;		/* the Wanted page */
	gchar      *name;		/* the name filter */
	gchar      *state;		/* a state's name, or NULL for all */
	gchar      *view_asked;
	AxisWebView view;
	gchar      *sort_asked;
	const AxisWebSort *sort;	/* the order; NULL for the Wanted page's only one */
	guint       offset;
	gint64      user_id;
	gboolean    naming_set;		/* music.naming was chosen */
	AxisWebListFilter *filter;	/* NULL for the Wanted page, which has the name alone */
	AxisMusicListPage page;	/* those of this page */
	GPtrArray  *posters;		/* gchar * (nullable), one per fact */
	GError     *error;
} ListWork;

static void
list_work_free(gpointer data)
{
	ListWork *work = data;

	g_free(work->name);
	g_free(work->state);
	g_free(work->view_asked);
	g_free(work->sort_asked);
	axis_web_list_filter_free(work->filter);
	axis_music_list_page_clear(&work->page);
	g_clear_pointer(&work->posters, g_ptr_array_unref);
	g_clear_error(&work->error);
	g_free(work);
}

static void
list_run(
	AxisMusic *self,
	gpointer   data
){
	ListWork *work = data;
	AxisAlbumState state = AXIS_ALBUM_WANTED;
	guint states = 0;
	guint i;

	/* Wanted: every album Axis is to get, whether a search of it is under
	 * way or it needs attention. */
	if (work->wanted)
		states = 1u << AXIS_ALBUM_WANTED | 1u << AXIS_ALBUM_SEARCHING | 1u << AXIS_ALBUM_ATTENTION;
	else if (work->state != NULL && axis_album_state_from_name(work->state, &state))
		states = 1u << state;
	axis_web_view_choose(self->pool, work->user_id, work->wanted ? "music-wanted" : "music", work->view_asked,
		&work->view);
	work->naming_set = self->settings != NULL && axis_settings_is_set(self->settings, AXIS_MUSIC_SETTING_NAMING);
	if (!work->wanted)
		work->sort = axis_web_sort_choose(self->pool, work->user_id, "music", work->sort_asked, axis_web_sorts_music);
	if (work->filter != NULL && !axis_meta_list_read_choices(self->pool, "SELECT title_id FROM music_album",
	        &work->filter->choices, &work->error))
		return;
	if (!axis_music_list_page(self, work->name, work->filter != NULL ? &work->filter->values : NULL, states, work->sort != NULL ? work->sort->sort : AXIS_META_LIST_TITLE,
	        work->offset, LIST_PAGE, &work->page, &work->error))
		return;
	work->posters = g_ptr_array_new_with_free_func(g_free);
	for (i = 0; i < work->page.facts->len; i++) {
		const AxisAlbumFacts *facts = g_ptr_array_index(work->page.facts, i);

		g_ptr_array_add(work->posters, axis_meta_artwork_find(self->meta, facts->provider, facts->poster_ref,
			AXIS_META_ART_POSTER, TRUE));
	}
}

/* For an administrator before the naming is chosen: where it is. */
static HtmxNode *
naming_hint(void)
{
	HtmxNode *line = HTMX_NODE(htmx_p_new());

	htmx_element_add_class(HTMX_ELEMENT(line), "notice");
	return words_with_link(line, "Choose how Axis names albums in your Music folders before it files any: ",
		"/music/settings#naming", "Open Music settings", ". Until you choose, it uses Artist/Album (Year)/NN - Title.");
}

static HtmxResponse *
list_done(
	AxisMusic   *self,
	HtmxRequest *request,
	gpointer     data
){
	ListWork *work = data;
	g_autoptr(HtmxDiv) content = htmx_div_new();
	gboolean admin = axis_web_request_is_admin(request);
	g_autofree gchar *next = NULL;
	g_autofree gchar *previous = NULL;
	AxisWebListAddress address;
	const gchar *title = work->wanted ? "Wanted albums" : "Music";
	guint total = 0;
	guint i;

	if (work->error != NULL)
		return axis_web_internal_error(request, work->error);
	for (i = 0; i < AXIS_ALBUM_N_STATES; i++)
		total += work->page.counts[i];
	ADD(content, heading(1, title));
	ADD(content, axis_web_page_intro(work->wanted ? "The albums Axis is to get, each with why. Axis searches for an "
		"album once it is out and has a Music folder, downloads a release that the album's format profile accepts, "
		"and imports it. It can ask Soulseek too, if that is switched on." :
		"The albums Axis looks after for you, each with its state. Axis searches for the albums it is to get, "
		"downloads them and imports them. It can ask Soulseek too, if that is switched on."));
	{
		HtmxNode *notice = done_notice(request, NULL);

		if (notice != NULL)
			ADD(content, notice);
	}
	if (admin && !work->naming_set)
		ADD(content, naming_hint());
	if (admin) {
		HtmxP *line = htmx_p_new();

		ADD(line, axis_web_browser_link("/music/add", "Add music"));
		ADD(content, line);
	}

	memset(&address, 0, sizeof(address));
	address.path = work->wanted ? "/music/wanted" : "/music";
	address.state = work->wanted ? NULL : work->state;
	address.name = work->name;
	address.filter = work->filter;
	address.sort = work->sort != NULL ? work->sort->name : NULL;
	address.view = work->view;
	address.per_page = LIST_PAGE;
	if (work->offset % LIST_PAGE == 0)
		address.page = work->offset / LIST_PAGE + 1;
	if (!work->wanted) {
		HtmxNav *nav = htmx_nav_new();
		HtmxUl *tabs = htmx_ul_new();

		htmx_element_add_class(HTMX_ELEMENT(nav), "kind-tabs");
		htmx_element_set_attribute(HTMX_ELEMENT(nav), "aria-label", "Albums by state");
		ADD(tabs, axis_web_list_tab_new(&address, NULL, "All", total));
		for (i = 0; i < AXIS_ALBUM_N_STATES; i++) {
			if (work->page.counts[i] == 0 && g_strcmp0(work->state, axis_album_state_name(i)) != 0)
				continue;
			ADD(tabs, axis_web_list_tab_new(&address, axis_album_state_name(i), axis_album_state_label(i),
				work->page.counts[i]));
		}
		ADD(nav, tabs);
		ADD(content, nav);
	}
	ADD(content, axis_web_list_bar_new(&address, "music", work->wanted ? NULL : axis_web_sorts_music,
		work->page.facts->len > 0));
	if (!work->wanted) {
		HtmxNode *letters = axis_web_list_letters_new(&address, &work->page.letters);

		if (letters != NULL)
			ADD(content, letters);
	}

	if (work->page.facts->len == 0 && axis_web_list_is_filtered(&address)) {
		ADD(content, axis_web_list_nothing_new(&address, "albums"));
	} else if (work->page.facts->len == 0) {
		ADD(content, axis_web_storage_text("no-results", total == 0 ? (admin ? "No albums yet. Add one: find it by "
			"its artist or its title." : "No albums yet. An administrator adds them.") :
			work->wanted ? "No album is wanted now." : "No album is in this state. Choose All to see "
			"every album."));
	} else {
		AxisWebTitleRow *rows = g_new0(AxisWebTitleRow, work->page.facts->len);

		for (i = 0; i < work->page.facts->len; i++) {
			const AxisAlbumFacts *facts = g_ptr_array_index(work->page.facts, i);
			gchar *reason = NULL;
			AxisAlbumState state = axis_album_derive(facts, &reason);

			rows[i].href = album_href(facts->id);
			rows[i].title = facts->title;
			rows[i].year = facts->year;
			rows[i].kind = AXIS_META_KIND_ALBUM;
			rows[i].provider = facts->provider;
			rows[i].poster_ref = facts->poster_ref;
			rows[i].poster = g_ptr_array_index(work->posters, i);
			rows[i].mark = state_badge(state);
			rows[i].state = axis_album_state_label(state);
			rows[i].reason = reason;
			rows[i].attention = state == AXIS_ALBUM_ATTENTION;
			rows[i].facts = facts->artist;
			rows[i].quality = facts->artist;
			/* (Of the table alone, which has the column.) */
			rows[i].size = g_array_index(work->page.sizes, gint64, i);
			if (rows[i].size == 0)
				rows[i].size = -1;
			rows[i].added_us = facts->added_us;
			if (facts->artist != NULL)
				rows[i].line = facts->year > 0 ? g_strdup_printf("%s, %d", facts->artist, facts->year) :
					g_strdup(facts->artist);
		}
		ADD(content, axis_web_titles_new(work->view, "Album", "Artist", rows, work->page.facts->len));
		for (i = 0; i < work->page.facts->len; i++) {
			g_free((gchar *)rows[i].href);
			g_free((gchar *)rows[i].reason);
			g_free((gchar *)rows[i].line);
			axis_web_title_row_clear(&rows[i]);
		}
		g_free(rows);
	}
	if (work->offset + work->page.facts->len < work->page.matching)
		next = g_strdup_printf("%u", work->offset + LIST_PAGE);
	if (work->offset > 0)
		previous = g_strdup_printf("%u", work->offset > LIST_PAGE ? work->offset - LIST_PAGE : 0);
	ADD(content, axis_web_list_foot_new(&address, work->page.matching, work->page.facts->len, "album", "albums", next,
		previous));
	if (work->page.facts->len > 0)
		ADD(content, music_attribution(NULL, NULL, TRUE));
	return axis_web_page_respond(request, title, HTMX_NODE(content));
}

static HtmxResponse *
start_list(
	HtmxRequest *request,
	gpointer     user_data,
	gboolean     wanted
){
	ListWork *work = g_new0(ListWork, 1);
	const gchar *name = htmx_request_get_query_param(request, "q");
	const gchar *state = htmx_request_get_query_param(request, "state");
	const gchar *view = htmx_request_get_query_param(request, "view");
	const gchar *sort = htmx_request_get_query_param(request, "sort");
	const gchar *after = htmx_request_get_query_param(request, "after");
	const gchar *before = htmx_request_get_query_param(request, "before");
	AxisAlbumState parsed;

	work->wanted = wanted;
	if (name != NULL && name[0] != '\0' && strlen(name) <= MAX_QUERY_BYTES && g_utf8_validate(name, -1, NULL))
		work->name = g_strstrip(g_strdup(name));
	if (state != NULL && axis_album_state_from_name(state, &parsed))
		work->state = g_strdup(state);
	if (view != NULL && strlen(view) <= 16)
		work->view_asked = g_strdup(view);
	if (sort != NULL)
		work->sort_asked = g_strndup(sort, 16);
	if (after != NULL || before != NULL)
		work->offset = (guint)MIN(after != NULL ? number_of(after) : number_of(before), 1000000);
	else
		work->offset = (axis_web_list_page_asked(request) - 1) * LIST_PAGE;
	work->user_id = axis_web_request_get_user_id(request);
	if (!wanted)
		work->filter = axis_web_list_filter_new(request, AXIS_WEB_FILTER_ARTIST);
	return axis_music_web_dispatch(user_data, request, list_run, list_done, work, list_work_free);
}

static HtmxResponse *
handle_list(HtmxRequest *request, GHashTable *params, gpointer user_data)
{
	return start_list(request, user_data, FALSE);
}

static HtmxResponse *
handle_wanted(HtmxRequest *request, GHashTable *params, gpointer user_data)
{
	return start_list(request, user_data, TRUE);
}

/* ── Artists ────────────────────────────────────────────────────── */

typedef struct
{
	GPtrArray *artists;
	GError    *error;
} ArtistsWork;

static void
artists_work_free(gpointer data)
{
	ArtistsWork *work = data;

	g_clear_pointer(&work->artists, g_ptr_array_unref);
	g_clear_error(&work->error);
	g_free(work);
}

static void
artists_run(
	AxisMusic *self,
	gpointer   data
){
	ArtistsWork *work = data;

	(void)axis_music_artists(self, &work->artists, &work->error);
}

/* An artist's name, and its disambiguation after it: two artists of one
 * name are told apart by it. */
static HtmxNode *
artist_name_node(
	const gchar *name,
	const gchar *disambiguation,
	const gchar *href
){
	HtmxSpan *cell = htmx_span_new();
	HtmxBdi *words = htmx_bdi_new();

	htmx_node_set_text_content(HTMX_NODE(words), name);
	if (href != NULL) {
		HtmxA *link = htmx_a_new_with_href(href);

		ADD(link, words);
		ADD(cell, link);
	} else {
		ADD(cell, words);
	}
	if (disambiguation != NULL) {
		g_autofree gchar *text = g_strdup_printf(" (%s)", disambiguation);

		ADD(cell, text_node(HTMX_NODE(htmx_span_new()), "help", text));
	}
	return HTMX_NODE(cell);
}

static HtmxResponse *
artists_done(
	AxisMusic   *self,
	HtmxRequest *request,
	gpointer     data
){
	ArtistsWork *work = data;
	g_autoptr(HtmxDiv) content = htmx_div_new();
	static const AxisWebColumn columns[] = {
		{ "Artist", AXIS_WEB_COL_NAME },
		{ "Albums in Music", AXIS_WEB_COL_COUNT },
		{ "Since", AXIS_WEB_COL_DATE },
		{ NULL, 0 }
	};
	guint i;

	if (work->error != NULL)
		return axis_web_internal_error(request, work->error);
	ADD(content, heading(1, "Artists"));
	ADD(content, axis_web_page_intro("The artists that have albums in Axis. An artist's page lists all of its albums "
		"by type, and adds the ones you tick. Axis adds no later album of an artist by itself unless you follow the "
		"artist."));
	if (work->artists->len == 0) {
		ADD(content, axis_web_storage_text("no-results", "No artists yet: an artist is here once one of its albums is "
			"in Music."));
	} else {
		HtmxNode *table = axis_web_table_new("music-artists", columns);
		HtmxTbody *body = htmx_tbody_new();

		for (i = 0; i < work->artists->len; i++) {
			const AxisMusicArtistRow *row = g_ptr_array_index(work->artists, i);
			g_autofree gchar *href = artist_href(row->artist_id);
			g_autofree gchar *count = g_strdup_printf("%u", row->albums);
			g_autofree gchar *since = axis_web_storage_format_time(row->added_us, "");
			HtmxTr *tr = htmx_tr_new();
			HtmxTd *name = htmx_td_new();

			ADD(name, artist_name_node(row->name, row->disambiguation, href));
			if (row->followed)
				ADD(name, text_node(HTMX_NODE(htmx_span_new()), "help", " - followed"));
			ADD(tr, name);
			ADD(tr, htmx_td_new_with_text(count));
			ADD(tr, htmx_td_new_with_text(since));
			ADD(body, tr);
		}
		ADD(table, body);
		ADD(content, table);
	}
	return axis_web_page_respond(request, "Artists", HTMX_NODE(content));
}

static HtmxResponse *
handle_artists(HtmxRequest *request, GHashTable *params, gpointer user_data)
{
	return axis_music_web_dispatch(user_data, request, artists_run, artists_done, g_new0(ArtistsWork, 1),
		artists_work_free);
}

/* ── History ────────────────────────────────────────────────────── */

typedef struct
{
	gint64     before;
	GPtrArray *events;
	GError    *error;
} HistoryWork;

static void
history_work_free(gpointer data)
{
	HistoryWork *work = data;

	g_clear_pointer(&work->events, g_ptr_array_unref);
	g_clear_error(&work->error);
	g_free(work);
}

static void
history_run(
	AxisMusic *self,
	gpointer   data
){
	HistoryWork *work = data;

	(void)axis_music_history(self, 0, work->before, HISTORY_PAGE, &work->events, &work->error);
}

static HtmxNode *
history_table(
	const GPtrArray *events,
	gboolean         with_album
){
	static const AxisWebColumn columns[] = {
		{ "When", AXIS_WEB_COL_DATE },
		{ "Album", AXIS_WEB_COL_NAME },
		{ "What", AXIS_WEB_COL_WIDE },
		{ "By", AXIS_WEB_COL_TEXT },
		{ NULL, 0 }
	};
	static const AxisWebColumn own_columns[] = {
		{ "When", AXIS_WEB_COL_DATE },
		{ "What", AXIS_WEB_COL_WIDE },
		{ "By", AXIS_WEB_COL_TEXT },
		{ NULL, 0 }
	};
	HtmxNode *table = with_album ? axis_web_table_new("music-history", columns) :
		axis_web_table_new("music-own-history", own_columns);
	HtmxTbody *body = htmx_tbody_new();
	guint i;

	for (i = 0; i < events->len; i++) {
		const AxisMusicEvent *event = g_ptr_array_index(events, i);
		g_autofree gchar *when = axis_web_storage_format_time(event->at_us, "");
		HtmxTr *row = htmx_tr_new();

		ADD(row, htmx_td_new_with_text(when));
		if (with_album) {
			HtmxTd *cell = htmx_td_new();
			HtmxBdi *name = htmx_bdi_new();

			htmx_node_set_text_content(HTMX_NODE(name), event->label);
			if (event->album_id > 0) {
				g_autofree gchar *href = album_href(event->album_id);
				HtmxA *link = htmx_a_new_with_href(href);

				ADD(link, name);
				ADD(cell, link);
			} else {
				ADD(cell, name);
			}
			ADD(row, cell);
		}
		ADD(row, htmx_td_new_with_text(event->text));
		ADD(row, htmx_td_new_with_text(event->by_user != NULL ? event->by_user : "Axis"));
		ADD(body, row);
	}
	ADD(table, body);
	return table;
}

static HtmxResponse *
history_done(
	AxisMusic   *self,
	HtmxRequest *request,
	gpointer     data
){
	HistoryWork *work = data;
	g_autoptr(HtmxDiv) content = htmx_div_new();

	if (work->error != NULL)
		return axis_web_internal_error(request, work->error);
	ADD(content, heading(1, "Music history"));
	ADD(content, axis_web_page_intro("What Axis did for albums, the latest first: added, changed and removed, and "
		"who did it."));
	if (work->events->len == 0) {
		ADD(content, axis_web_storage_text("no-results", "Nothing yet."));
	} else {
		ADD(content, history_table(work->events, TRUE));
		if (work->events->len == HISTORY_PAGE) {
			const AxisMusicEvent *last = g_ptr_array_index(work->events, work->events->len - 1);
			g_autofree gchar *href = g_strdup_printf("/music/history?before=%" G_GINT64_FORMAT, last->id);

			ADD(content, axis_web_pager_cursor_new(work->before > 0 ? "/music/history" : NULL, NULL, href));
		}
	}
	return axis_web_page_respond(request, "Music history", HTMX_NODE(content));
}

static HtmxResponse *
handle_history(HtmxRequest *request, GHashTable *params, gpointer user_data)
{
	HistoryWork *work = g_new0(HistoryWork, 1);

	work->before = number_of(htmx_request_get_query_param(request, "before"));
	return axis_music_web_dispatch(user_data, request, history_run, history_done, work, history_work_free);
}

/* ── An album's page ────────────────────────────────────────────── */

typedef struct
{
	gint64          id;
	gboolean        admin;
	AxisAlbumFacts *facts;
	AxisMetaTitle  *title;		/* (nullable) its stored record */
	gchar          *poster;
	GPtrArray      *releases;	/* AxisMetaMusicRelease, the reference first */
	GPtrArray      *events;
	GPtrArray      *profiles;
	GPtrArray      *folders;
	gboolean        fragment;	/* the part that is polled while its releases are fetched */
	gboolean        fetching;	/* the job that fetches its releases is queued or running */
	gchar          *failed;		/* (nullable) why MusicBrainz did not give them, a while ago */
	gint64          retry_us;	/* when an administrator's visit asks again */
	gchar          *soulseek;	/* (nullable) how Soulseek's part of its searches stands */
	gboolean        searches;	/* this Axis searches for music (an indexer and a download client) */
	AxisAcquireSearchInfo *search;	/* (nullable) its last automatic search */
	GPtrArray      *candidates;	/* AxisAcquireCandidate: what it found */
	GPtrArray      *blocks;		/* AxisAcquireBlock: its blocklist (an administrator's page) */
	gboolean        changed;	/* File these songs: shown again, as its question changed */
	gchar          *untagged;	/* (nullable) "Filed without tags: ..." (stage 1c's tags) */
	const gchar    *how;		/* File these songs, shown again: the answer posted */
	AxisMusicSongs *songs;		/* (nullable) its songs that have a file (stage 2) */
	AxisMusicMatched matched;	/* with a chosen release: its songs against it, as Match the songs again would leave them */
	gint64          copy_unit;	/* a copy on disk its search waits for (Music on disk), 0 for none */
	gchar          *copy_folder;	/* that copy's folder, shown */
	gchar          *copy_root;	/* and its Music folder's name */
	AxisMusicRemoval *removal;	/* (nullable) Remove's page: its files, and whether they can be recycled */
	GPtrArray      *renames;	/* (nullable) Remove's page: AxisLibraryRename, when it is renamed in part */
	AxisMusicAlbumTags *tags;	/* (nullable) the last comparison of its files' tags (an administrator's page) */
	GError         *error;
} AlbumWork;

static void
album_work_free(gpointer data)
{
	AlbumWork *work = data;

	g_clear_pointer(&work->facts, axis_album_facts_free);
	g_clear_pointer(&work->title, axis_meta_title_free);
	g_free(work->poster);
	g_clear_pointer(&work->releases, g_ptr_array_unref);
	g_clear_pointer(&work->events, g_ptr_array_unref);
	g_clear_pointer(&work->profiles, g_ptr_array_unref);
	g_clear_pointer(&work->folders, g_ptr_array_unref);
	g_free(work->failed);
	g_clear_pointer(&work->search, axis_acquire_search_info_free);
	g_free(work->soulseek);
	g_clear_pointer(&work->candidates, g_ptr_array_unref);
	g_clear_pointer(&work->blocks, g_ptr_array_unref);
	g_free(work->untagged);
	g_clear_pointer(&work->songs, axis_music_songs_free);
	axis_music_matched_clear(&work->matched);
	g_free(work->copy_folder);
	g_free(work->copy_root);
	g_clear_pointer(&work->removal, axis_music_removal_free);
	g_clear_pointer(&work->renames, g_ptr_array_unref);
	g_clear_pointer(&work->tags, axis_music_album_tags_free);
	g_clear_error(&work->error);
	g_free(work);
}

/* The songs of the album in the library that were filed without Axis's
 * tags for a reason (design.md section 8), in one line: how many, and the
 * reasons, each once; %NULL when none was. */
static gboolean
untagged_line(
	AxisMusic  *self,
	gint64      album,
	gchar     **line,
	GError    **error
){
	g_autoptr(AxisDbResult) result = NULL;
	g_autofree gchar *id = g_strdup_printf("%" G_GINT64_FORMAT, album);
	const gchar *params[1];
	gint64 n = 0;

	*line = NULL;
	params[0] = id;
	if (!axis_db_pool_exec(self->pool, "SELECT count(*), left(string_agg(DISTINCT f.tags_note, '; '"
	        " ORDER BY f.tags_note), 2000) FROM music_file f JOIN library_file lf ON lf.id = f.file_id"
	        " WHERE f.album_id = $1::bigint AND f.tags = 'own' AND f.tags_note IS NOT NULL AND lf.state = 'present'",
	        1, params, &result, error))
		return FALSE;
	if (axis_db_result_get_n_rows(result) == 1 && axis_db_result_get_int64(result, 0, 0, &n) && n > 0)
		*line = g_strdup_printf("Filed without tags: %" G_GINT64_FORMAT " %s, filed as %s came. Why: %s.", n,
			n == 1 ? "song" : "songs", n == 1 ? "it" : "they", axis_db_result_get_text(result, 0, 1));
	return TRUE;
}

/* (R10.)  Of an album with a chosen release, its songs in the library that
 * are on no track of it: nothing says which track they are, or they were
 * there before a choice matched the songs, or came from a folder recognized
 * since; those of them that are another file of a song that the release has;
 * those on a track by their earlier match alone, or by the recording that the
 * file names against its title; and its songs whose files are
 * not there, which a choice leaves out. */
static gboolean
unplaced_songs(
	AxisMusic  *self,
	AlbumWork  *work
){
	AxisDbConn *conn;
	gboolean ok;

	if (work->facts->chosen_release_id == 0 || work->facts->chosen_elsewhere)
		return TRUE;
	conn = axis_db_pool_acquire(self->pool, &work->error);
	if (conn == NULL)
		return FALSE;
	ok = axis_music_identify_match_songs(conn, work->id, work->facts->title_id, work->facts->chosen_release_id, FALSE,
		&work->matched, &work->error);
	axis_db_pool_release(self->pool, conn);
	return ok;
}

/* Whether the album's releases are being fetched, or failed to be a while
 * ago; for an administrator, when they were never fetched and nothing
 * failed of late, the job that fetches them is queued (it asks MusicBrainz
 * after the page is answered).  A person who is not an administrator sees
 * what is stored, and asks nothing. */
static gboolean
releases_state(
	AxisMusic  *self,
	AlbumWork  *work,
	gboolean    queue
){
	if (work->facts->releases_fetched)
		return TRUE;
	if (!axis_music_releases_pending(self, work->facts->title_id, &work->fetching, &work->error))
		return FALSE;
	if (work->fetching)
		return TRUE;
	if (axis_music_recent_failure(self, AXIS_MUSIC_FAILED_RELEASES, work->facts->title_id, NULL, &work->retry_us,
	        &work->failed))
		return TRUE;
	if (!queue || !work->admin)
		return TRUE;
	if (!axis_music_queue_releases(self, work->facts->title_id, &work->error))
		return FALSE;
	work->fetching = TRUE;
	return TRUE;
}

/* The release the songs are counted against, among @releases. */
static const AxisMetaMusicRelease *
counted_of(AlbumWork *work)
{
	gint64 counted = axis_album_counted_release(work->facts);
	guint i;

	for (i = 0; counted != 0 && work->releases != NULL && i < work->releases->len; i++) {
		const AxisMetaMusicRelease *release = g_ptr_array_index(work->releases, i);

		if (release->id == counted)
			return release;
	}
	return NULL;
}

static void
album_run(
	AxisMusic *self,
	gpointer   data
){
	AlbumWork *work = data;
	g_autoptr(GArray) ids = g_array_new(FALSE, FALSE, sizeof(gint64));
	g_autoptr(GPtrArray) titles = NULL;

	if (!axis_music_get(self, work->id, &work->facts, &work->error) || work->facts == NULL)
		return;
	/* The part that is polled: only whether they are being fetched. */
	if (!releases_state(self, work, !work->fragment) || work->fragment)
		return;
	g_array_append_val(ids, work->facts->title_id);
	if (!axis_meta_load_titles(self->meta, ids, &titles, &work->error) ||
	    !axis_meta_music_load_releases(self->meta, work->facts->title_id, TRUE, &work->releases, &work->error) ||
	    !axis_music_history(self, work->id, 0, ALBUM_HISTORY, &work->events, &work->error) ||
	    !untagged_line(self, work->id, &work->untagged, &work->error) || !unplaced_songs(self, work))
		return;
	if (titles->len > 0)
		work->title = g_ptr_array_steal_index(titles, 0);
	work->poster = axis_meta_artwork_find(self->meta, work->facts->provider, work->facts->poster_ref,
		AXIS_META_ART_POSTER, TRUE);
	/* Its songs that have a file; what a browser makes of each, for an
	 * administrator, who plays them. */
	{
		const AxisMetaMusicRelease *counted = counted_of(work);

		if (counted != NULL && (work->songs = axis_music_songs_load(self, work->id, work->facts->title,
		        work->facts->artist, counted, work->admin && self->preview != NULL, &work->error)) == NULL)
			return;
	}
	if (work->admin && (!axis_music_profiles(self, &work->profiles, &work->error) ||
	    !axis_music_folders(self, &work->folders, &work->error) ||
	    !axis_music_album_tags_load(self, work->id, &work->tags, &work->error)))
		return;
	/* Its last automatic search, with what it found; its blocklist. */
	work->searches = axis_music_searches(self);
	if (work->searches && (!axis_music_get_search(self, work->id, FALSE, &work->search, &work->candidates, NULL,
	        &work->error) || (work->admin && !axis_music_blocklist(self, work->id, &work->blocks, &work->error))))
		return;
	if (work->searches) {
		g_autofree gchar *left_out = NULL;
		gboolean soon = FALSE;

		if (!axis_music_soulseek_says(self, work->id, &work->soulseek, &soon, &left_out, &work->error))
			return;
	}
	/* (Stage 4's second part.)  A copy of it on disk that its search waits
	 * for, as the schedule does (AXIS_MUSIC_COPY_WAITS_SQL). */
	if (work->searches && work->facts->get_missing) {
		g_autoptr(AxisDbResult) row = NULL;
		g_autofree gchar *id = g_strdup_printf("%" G_GINT64_FORMAT, work->id);
		const gchar *params[1];

		params[0] = id;
		if (!axis_db_pool_exec(self->pool, "SELECT cw.id, cw.shown, r.name FROM music_disk_unit cw"
		        " JOIN library_root r ON r.id = cw.root_id WHERE cw.album_id = $1::bigint AND "
		        AXIS_MUSIC_COPY_WAITING_SQL("cw") " ORDER BY cw.id LIMIT 1", 1, params, &row, &work->error))
			return;
		if (axis_db_result_get_n_rows(row) > 0) {
			axis_db_result_get_int64(row, 0, 0, &work->copy_unit);
			work->copy_folder = g_strdup(axis_db_result_get_text(row, 0, 1));
			work->copy_root = g_strdup(axis_db_result_get_text(row, 0, 2));
		}
	}
}

/* "CD", "2 x CD", "CD + DVD-Video": a release's media in a few words. */
static gchar *
media_words(const AxisMetaMusicRelease *release)
{
	g_autoptr(GString) text = g_string_new(NULL);
	guint i;

	for (i = 0; release->media != NULL && i < release->media->len; i++) {
		const AxisMetaMusicMedium *medium = g_ptr_array_index(release->media, i);

		if (i > 0)
			g_string_append(text, " + ");
		g_string_append(text, medium->format != NULL ? medium->format : "Not stated");
	}
	return g_string_free(g_steal_pointer(&text), FALSE);
}

/* "Getting its releases": the part of the album's page that htmx asks for
 * every 3 seconds (no script of the page's own) while the job that fetches
 * them is queued or running; when it ends, the page is drawn again with
 * them. */
static HtmxNode *
fetching_block(AlbumWork *work)
{
	HtmxDiv *block = htmx_div_new();
	g_autofree gchar *href = g_strdup_printf("/music/albums/%" G_GINT64_FORMAT "/fetching", work->id);

	htmx_element_set_id(HTMX_ELEMENT(block), "album-fetching");
	htmx_element_add_class(HTMX_ELEMENT(block), "music-fetching");
	htmx_element_set_attribute(HTMX_ELEMENT(block), "hx-get", href);
	htmx_element_set_attribute(HTMX_ELEMENT(block), "hx-trigger", "every 3s");
	htmx_element_set_attribute(HTMX_ELEMENT(block), "hx-swap", "outerHTML");
	ADD(block, axis_web_storage_text("help", "Getting its releases from MusicBrainz. This part of the page fills in "
		"by itself when they come; you can also reload the page."));
	return HTMX_NODE(block);
}

static HtmxNode *
releases_card(
	HtmxRequest *request,
	AlbumWork   *work
){
	static const AxisWebColumn columns[] = {
		{ "Release", AXIS_WEB_COL_NAME },
		{ "Released", AXIS_WEB_COL_TEXT },
		{ "Country", AXIS_WEB_COL_CODE },
		{ "Media", AXIS_WEB_COL_TEXT },
		{ "Tracks", AXIS_WEB_COL_COUNT },
		{ "", AXIS_WEB_COL_ACTIONS },
		{ NULL, 0 }
	};
	HtmxNode *card = card_new("Releases");
	gint64 counted = axis_album_counted_release(work->facts);
	guint i;

	htmx_element_set_id(HTMX_ELEMENT(card), "releases");
	if (work->fetching) {
		ADD(card, fetching_block(work));
		return card;
	}
	if (work->failed != NULL) {
		g_autofree gchar *when = axis_web_storage_format_time(work->retry_us, "");
		g_autofree gchar *text = g_strdup_printf("MusicBrainz did not answer when Axis asked for its releases: %s. "
			"%s", work->failed, work->admin ? "" : "Axis asks again when an administrator opens this page later.");

		ADD(card, axis_web_storage_text("notice notice-warning", g_strstrip(text)));
		if (work->admin) {
			g_autofree gchar *action = g_strdup_printf("/music/albums/%" G_GINT64_FORMAT "/fetch", work->id);
			g_autofree gchar *after = g_strdup_printf("An administrator's visit asks again after %s; Try again asks "
				"now.", when);
			HtmxForm *form = post_form(request, action);

			ADD(card, axis_web_storage_text("help", after));
			ADD(form, submit_button("Try again", "button-primary"));
			ADD(card, form);
		}
		return card;
	}
	if (!work->facts->releases_fetched) {
		ADD(card, axis_web_storage_text("help", "Its releases have not been asked of MusicBrainz yet: Axis asks "
			"when an administrator opens this page."));
		return card;
	}
	if (work->releases == NULL || work->releases->len == 0) {
		ADD(card, axis_web_storage_text("help", "MusicBrainz lists no release of it yet. Axis asks again when it "
			"refreshes the album's details."));
		return card;
	}
	ADD(card, axis_web_storage_text("help", "Each release is one edition of the album. Its songs are counted against "
		"the reference release (the earliest official one with the fewest tracks) unless you choose another: then "
		"the songs in the library are matched to its tracks, and only that release matches when files are imported."));
	{
		HtmxNode *table = axis_web_table_new("music-releases", columns);
		HtmxTbody *body = htmx_tbody_new();

		for (i = 0; i < work->releases->len; i++) {
			const AxisMetaMusicRelease *release = g_ptr_array_index(work->releases, i);
			g_autofree gchar *when = date_words(release->date, release->precision);
			g_autofree gchar *media = media_words(release);
			g_autofree gchar *tracks = g_strdup_printf("%d", axis_meta_music_release_tracks(release));
			g_autoptr(GString) name = g_string_new(release->title);
			HtmxTr *row = htmx_tr_new();
			HtmxTd *what = htmx_td_new();
			HtmxTd *act = htmx_td_new();

			if (release->disambiguation != NULL)
				g_string_append_printf(name, " (%s)", release->disambiguation);
			ADD(what, text_node(HTMX_NODE(htmx_span_new()), NULL, name->str));
			if (release->id == counted)
				ADD(what, axis_web_browser_badge(release->id == work->facts->chosen_release_id ? "Chosen" :
					"Reference", "badge-note"));
			if (release->gone)
				ADD(what, axis_web_browser_badge("No longer listed", "badge-warn"));
			if (release->status != NULL && strcmp(release->status, "official") != 0) {
				g_autofree gchar *status = g_strdup_printf(" %s", release->status);

				ADD(what, text_node(HTMX_NODE(htmx_span_new()), "help", status));
			}
			ADD(row, what);
			ADD(row, htmx_td_new_with_text(when != NULL ? when : "Not known"));
			ADD(row, htmx_td_new_with_text(release->country != NULL ? release->country : ""));
			ADD(row, htmx_td_new_with_text(media));
			ADD(row, htmx_td_new_with_text(tracks));
			if (work->admin && !release->gone && release->id != work->facts->chosen_release_id) {
				g_autofree gchar *action = g_strdup_printf("/music/albums/%" G_GINT64_FORMAT "/release", work->id);
				g_autofree gchar *value = g_strdup_printf("%" G_GINT64_FORMAT, release->id);
				g_autofree gchar *aria = g_strdup_printf("Choose the release of %s, %s tracks", when != NULL ? when :
					"no date", tracks);
				HtmxForm *form = post_form(request, action);
				HtmxNode *button = submit_button("Choose", "button-small");

				ADD(form, hidden("release", value));
				htmx_element_set_attribute(HTMX_ELEMENT(button), "aria-label", aria);
				ADD(form, button);
				ADD(act, form);
			}
			ADD(row, act);
			ADD(body, row);
		}
		ADD(table, body);
		ADD(card, table);
	}
	if (work->admin && work->facts->chosen_release_id != 0) {
		g_autofree gchar *action = g_strdup_printf("/music/albums/%" G_GINT64_FORMAT "/release", work->id);
		HtmxForm *form = post_form(request, action);

		ADD(form, hidden("release", "0"));
		ADD(form, submit_button("Use the reference release", NULL));
		ADD(card, form);
	}
	return card;
}

/* What the album's history says of the release chosen last, or dropped, or
 * %NULL. */
static const gchar *
choice_said(const AlbumWork *work)
{
	guint i;

	for (i = 0; work->events != NULL && i < work->events->len; i++) {
		const AxisMusicEvent *event = g_ptr_array_index(work->events, i);

		if (g_strcmp0(event->kind, "release_chosen") == 0)
			return event->text;
	}
	return NULL;
}

/* (R10.)  What the Songs card says of the album's songs that are on no track
 * of the chosen release, or away, and the way to match them again: also when
 * every one is on a track, since a match may be wrong. */
static void
add_unplaced(
	HtmxNode    *card,
	HtmxRequest *request,
	AlbumWork   *work
){
	const AxisMusicMatched *matched = &work->matched;

	if (matched->off->len > 0) {
		g_autofree gchar *names = axis_music_names_said(matched->off, AXIS_MUSIC_UNPLACED_SAID);
		g_autofree gchar *line = g_strdup_printf("%u of the album's %u songs in the library %s on no track of the chosen "
			"release: %s.", matched->off->len, matched->songs, matched->off->len == 1 ? "is" : "are", names);

		ADD(card, axis_web_storage_text("notice notice-warning", line));
	}
	if (matched->copies->len > 0) {
		const gboolean one = matched->copies->len == 1;
		g_autofree gchar *names = axis_music_names_said(matched->copies, AXIS_MUSIC_UNPLACED_SAID);
		g_autofree gchar *line = g_strdup_printf("Another file is on the track that %s: %s. If %s, move or delete the "
			"files that you don't want, scan the library folder, and then select Match the songs again. If not, correct "
			"the title in the tags, scan the library folder, and then select Match the songs again.", one ?
			"this one names" : "these name", names, one ? "it is a second copy" : "they are second copies");

		ADD(card, axis_web_storage_text("help", line));
	}
	if (matched->earlier->len > 0) {
		const gboolean one = matched->earlier->len == 1;
		g_autofree gchar *names = axis_music_names_said(matched->earlier, AXIS_MUSIC_UNPLACED_SAID);
		g_autofree gchar *line = g_strdup_printf("%u of the songs %s on %s of the chosen release by %s earlier match only, "
			"since Axis has read no title in %s tags: %s. Check that %s.", matched->earlier->len, one ? "is" : "are", one ?
			"a track" : "tracks", one ? "its" : "their", one ? "its" : "their", names, one ? "it is that song" :
			"they are those songs");

		ADD(card, axis_web_storage_text("notice notice-warning", line));
	}
	if (matched->by_id->len > 0) {
		const gboolean one = matched->by_id->len == 1;
		g_autofree gchar *names = axis_music_names_said(matched->by_id, AXIS_MUSIC_UNPLACED_SAID);
		g_autofree gchar *line = g_strdup_printf("%u of the songs %s on %s of the chosen release only by the recording id "
			"in %s, which has the title of another song: %s. Check that %s.", matched->by_id->len, one ? "is" : "are",
			one ? "a track" : "tracks", one ? "its file" : "each file", names, one ? "it is that song" :
			"they are those songs");

		ADD(card, axis_web_storage_text("notice notice-warning", line));
	}
	if (matched->away->len > 0) {
		g_autofree gchar *names = axis_music_names_said(matched->away, AXIS_MUSIC_UNPLACED_SAID);
		g_autofree gchar *line = g_strdup_printf("The %s of %u more of its songs %s missing, so %s not matched to the "
			"chosen release: %s.", matched->away->len == 1 ? "file" : "files", matched->away->len, matched->away->len
			== 1 ? "is" : "are", matched->away->len == 1 ? "it is" : "they are", names);

		ADD(card, axis_web_storage_text("notice notice-warning", line));
	}
	if (matched->songs == 0)
		return;
	if (matched->too_many) {
		g_autofree gchar *line = g_strdup_printf("Axis doesn't match the songs of this album to the chosen release: it "
			"matches at most %d songs to a release of at most %d tracks. The songs stay on the tracks they are on.",
			AXIS_MUSIC_ASSIGN_MAX_FILES, AXIS_MUSIC_ASSIGN_MAX_TRACKS);

		ADD(card, axis_web_storage_text("notice notice-warning", line));
		return;
	}
	if (work->admin && !work->facts->chosen_gone) {
		g_autoptr(AxisWebActionRow) row = axis_web_action_row_new(request);
		g_autofree gchar *action = g_strdup_printf("/music/albums/%" G_GINT64_FORMAT "/release", work->id);
		g_autofree gchar *chosen = g_strdup_printf("%" G_GINT64_FORMAT, work->facts->chosen_release_id);

		axis_web_action_row_set_small(row);
		ADD(axis_web_action_row_post(row, AXIS_WEB_ACTION_PLAIN, action, "Match the songs again"),
			hidden("release", chosen));
		ADD(card, axis_web_action_row_end(g_steal_pointer(&row)));
		ADD(card, axis_web_storage_text("help", "Compares the songs with the chosen release again, by what Axis last "
			"read of their files. A song goes to a track by its recording, or by its title and length together. One that "
			"nothing says a track of is on none, and is named here."));
	}
}

static HtmxNode *
tracks_card(
	HtmxRequest *request,
	AlbumWork   *work,
	const AxisMetaMusicRelease *release
){
	static const AxisWebColumn columns[] = {
		{ "#", AXIS_WEB_COL_CODE },
		{ "Song", AXIS_WEB_COL_WIDE },
		{ "Length", AXIS_WEB_COL_NUMBER },
		{ "In the library", AXIS_WEB_COL_WIDE },
		{ NULL, 0 }
	};
	HtmxNode *card = card_new("Songs");
	guint i;
	guint j;

	htmx_element_set_id(HTMX_ELEMENT(card), "songs");
	if (work->matched.off != NULL)
		add_unplaced(card, request, work);
	if (release == NULL) {
		ADD(card, axis_web_storage_text("help", "Its songs are listed once MusicBrainz lists a release of it."));
		return card;
	}
	for (i = 0; release->media != NULL && i < release->media->len; i++) {
		const AxisMetaMusicMedium *medium = g_ptr_array_index(release->media, i);
		HtmxNode *table;
		HtmxTbody *body;

		if (release->media->len > 1) {
			g_autofree gchar *name = medium->name != NULL ? g_strdup_printf("Disc %d: %s", medium->position,
				medium->name) : g_strdup_printf("Disc %d", medium->position);

			ADD(card, text_node(HTMX_NODE(htmx_h3_new()), NULL, name));
		}
		table = axis_web_table_new("music-songs", columns);
		body = htmx_tbody_new();
		for (j = 0; medium->tracks != NULL && j < medium->tracks->len; j++) {
			const AxisMetaMusicTrack *track = g_ptr_array_index(medium->tracks, j);
			g_autofree gchar *number = track->number != NULL ? g_strdup(track->number) :
				g_strdup_printf("%d", track->position);
			g_autofree gchar *length = length_words(track->length_ms > 0 ? track->length_ms :
				track->recording_length_ms);
			HtmxTr *row = htmx_tr_new();

			ADD(row, htmx_td_new_with_text(number));
			ADD(row, htmx_td_new_with_text(track->title != NULL ? track->title : track->recording_title));
			ADD(row, htmx_td_new_with_text(length));
			ADD(row, axis_music_songs_cell(request, work->id, work->songs, track->id));
			ADD(body, row);
		}
		ADD(table, body);
		ADD(card, table);
	}
	/* One list of the songs' links for another player (an administrator's). */
	if (work->admin && work->songs != NULL && work->songs->entries->len > 0 && work->facts != NULL) {
		g_autoptr(AxisWebActionRow) row = axis_web_action_row_new(request);
		g_autofree gchar *action = g_strdup_printf("/music/albums/%" G_GINT64_FORMAT "/play-list", work->id);

		axis_web_action_row_set_small(row);
		(void)axis_web_action_row_post(row, AXIS_WEB_ACTION_PLAIN, action, "Play in another player");
		ADD(card, axis_web_action_row_end(g_steal_pointer(&row)));
		ADD(card, axis_web_storage_text("help", "Downloads a list of links, each good for 4 hours, that VLC, mpv "
			"or another player opens. Anyone who has the list can play the songs until then."));
	}
	return card;
}

static HtmxNode *
settings_card(
	HtmxRequest *request,
	AlbumWork   *work
){
	HtmxNode *card = card_new("Album settings");
	g_autofree gchar *action = g_strdup_printf("/music/albums/%" G_GINT64_FORMAT "/edit", work->id);
	HtmxForm *form = post_form(request, action);

	htmx_element_set_id(HTMX_ELEMENT(card), "settings");
	ADD(form, profile_field(work->profiles, work->facts->profile_id, "album-profile"));
	ADD(form, folder_field(work->folders, work->facts->root_id, "album-root"));
	ADD(form, submit_button("Save", "button-primary"));
	ADD(card, form);
	return card;
}

/* "FLAC" for a stored format word. */
static const gchar *
release_format(const gchar *quality)
{
	return axis_music_judge_info()->label(quality);
}

/* What its last automatic search found, each release with its verdict:
 * taken, acceptable, or why not. */
static HtmxNode *
search_card(AlbumWork *work)
{
	static const AxisWebColumn columns[] = {
		{ "Release", AXIS_WEB_COL_NAME },
		{ "Format", AXIS_WEB_COL_TEXT },
		{ "Size", AXIS_WEB_COL_NUMBER },
		{ "From", AXIS_WEB_COL_TEXT },
		{ "Verdict", AXIS_WEB_COL_WIDE },
		{ NULL, 0 }
	};
	HtmxNode *card = card_new("Search");
	const AxisAcquireSearchInfo *s = work->search;
	HtmxNode *table;
	HtmxTbody *body;
	guint i;

	htmx_element_set_id(HTMX_ELEMENT(card), "search");
	if (!work->searches) {
		ADD(card, axis_web_storage_text(NULL, "This Axis does not search for music: it needs an indexer and a "
			"download client."));
		return card;
	}
	if (work->admin)
		ADD(card, axis_web_storage_text("help", "Search now asks the indexers that offer music at once and sends the "
			"best release the format profile accepts to a download client. Search by hand lists every release they "
			"answered, with why each is or is not taken, and grabs nothing by itself."));
	if (work->facts->next_search_us > 0 && work->facts->grab_id == 0 && work->facts->get_missing &&
	    work->facts->root_id != 0) {
		g_autofree gchar *when = axis_web_storage_format_time(work->facts->next_search_us, "");
		g_autofree gchar *line = g_strdup_printf("The next scheduled search is no sooner than %s.", when);

		ADD(card, axis_web_storage_text(NULL, line));
	}
	if (work->copy_unit > 0) {
		g_autofree gchar *href = g_strdup_printf("/music/on-disk?unit=%" G_GINT64_FORMAT, work->copy_unit);
		g_autofree gchar *after = g_strdup_printf(", in %s, so that Get this album does not look for songs that copy "
			"holds.", work->copy_root != NULL ? work->copy_root : "its Music folder");

		ADD(card, words_with_link(HTMX_NODE(htmx_p_new()), "The search waits until Axis has recognized the copy of "
			"this album in ", href, work->copy_folder != NULL && work->copy_folder[0] != '\0' ? work->copy_folder :
			"the top of the folder", after));
	}
	if (work->soulseek != NULL) {
		HtmxNode *line = axis_web_storage_text(NULL, work->soulseek);

		htmx_element_set_id(HTMX_ELEMENT(line), "search-soulseek");
		ADD(card, line);
	}
	if (work->facts->grab_queued && !work->facts->grab_completed) {
		g_autofree gchar *waits = axis_music_soulseek_fetch_waits(work->facts->grab_waits, work->facts->grab_next_us);
		g_autofree gchar *words = g_strdup_printf("The folder that was chosen on Soulseek is not downloading yet: %s",
			waits);
		HtmxNode *line = axis_web_storage_text(NULL, words);

		htmx_element_set_id(HTMX_ELEMENT(line), "search-soulseek-folder");
		ADD(card, line);
	}
	if (s == NULL) {
		ADD(card, axis_web_storage_text(NULL, "Not searched yet."));
		return card;
	}
	{
		g_autofree gchar *when = axis_web_storage_format_time(s->finished_us > 0 ? s->finished_us : s->started_us,
			"");
		g_autofree gchar *line = g_strdup_printf("%s %s%s%s.%s%s", s->finished_us > 0 ? "Searched" :
			"Searching since", when, s->requested_by != NULL ? " by " : "", s->requested_by != NULL ?
			s->requested_by : "", s->how != NULL ? " " : "", s->how != NULL ? s->how : "");

		ADD(card, axis_web_storage_text("film-search-line", line));
		if (s->outcome_text != NULL)
			ADD(card, axis_web_storage_text("film-outcome", s->outcome_text));
	}
	if (work->candidates == NULL || work->candidates->len == 0)
		return card;
	table = axis_web_table_new("album-releases", columns);
	body = htmx_tbody_new();
	for (i = 0; i < work->candidates->len; i++) {
		const AxisAcquireCandidate *c = g_ptr_array_index(work->candidates, i);
		g_autofree gchar *size = c->size_bytes >= 0 ? axis_quality_format_size(c->size_bytes) : NULL;
		g_autofree gchar *from = NULL;
		g_autoptr(GString) verdict = g_string_new(NULL);
		HtmxTr *row = htmx_tr_new();
		HtmxTd *name = htmx_td_new();
		HtmxBdi *bdi = htmx_bdi_new();
		guint j;

		if (c->protocol == AXIS_DOWNLOAD_TORRENT && c->seeders >= 0)
			from = g_strdup_printf("%s, %d seeder%s", c->indexer != NULL ? c->indexer : "Torrent", c->seeders,
				c->seeders == 1 ? "" : "s");
		else
			from = g_strdup(c->indexer != NULL ? c->indexer : axis_download_protocol_label(c->protocol));
		if (c->blocklisted)
			g_string_append(verdict, "On the blocklist. ");
		if (c->accepted)
			g_string_append(verdict, c->rank == 1 ? "Accepted, ranked first." : "Accepted.");
		for (j = 0; c->reasons != NULL && j < c->reasons->len; j++) {
			const AxisAcquireReason *r = g_ptr_array_index(c->reasons, j);

			if (r->text == NULL || r->text[0] == '\0')
				continue;
			g_string_append_printf(verdict, "%s%c%s%s", verdict->len > 0 ? " " : "", g_ascii_toupper(r->text[0]),
				r->text + 1, g_str_has_suffix(r->text, ".") ? "" : ".");
		}
		if (verdict->len == 0)
			g_string_append(verdict, c->match_text != NULL ? c->match_text : "Not taken.");
		/* (Text nodes: an indexer's words are escaped.) */
		htmx_node_set_text_content(HTMX_NODE(bdi), c->name);
		ADD(name, bdi);
		ADD(row, name);
		ADD(row, htmx_td_new_with_text(release_format(c->quality)));
		ADD(row, htmx_td_new_with_text(size != NULL ? size : ""));
		ADD(row, htmx_td_new_with_text(from));
		ADD(row, htmx_td_new_with_text(verdict->str));
		ADD(body, row);
	}
	ADD(table, body);
	ADD(card, table);
	return card;
}

/* The releases no search takes for this album, each with a way to take it
 * off. */
static HtmxNode *
blocklist_card(
	HtmxRequest *request,
	AlbumWork   *work
){
	static const AxisWebColumn columns[] = {
		{ "Release", AXIS_WEB_COL_NAME },
		{ "Why", AXIS_WEB_COL_WIDE },
		{ "When", AXIS_WEB_COL_DATE },
		{ "", AXIS_WEB_COL_ACTIONS },
		{ NULL, 0 }
	};
	HtmxNode *card = card_new("Blocklist");
	HtmxNode *table;
	HtmxTbody *body;
	guint i;

	htmx_element_set_id(HTMX_ELEMENT(card), "blocklist");
	if (work->blocks == NULL || work->blocks->len == 0) {
		ADD(card, axis_web_storage_text(NULL, "No release of this album is on the blocklist."));
		return card;
	}
	ADD(card, axis_web_storage_text("help", "No search takes these again, from any indexer. Taking one off lets a "
		"search take it; nothing is downloaded by that alone."));
	table = axis_web_table_new("album-blocklist", columns);
	body = htmx_tbody_new();
	for (i = 0; i < work->blocks->len; i++) {
		const AxisAcquireBlock *block = g_ptr_array_index(work->blocks, i);
		g_autofree gchar *when = axis_web_storage_format_time(block->created_us, "");
		g_autofree gchar *action = g_strdup_printf("/music/albums/%" G_GINT64_FORMAT "/blocklist/%" G_GINT64_FORMAT
			"/remove", work->id, block->id);
		g_autofree gchar *words = axis_acquire_block_words(block->reason, block->created_by);
		/* A fake release's text says so itself. */
		g_autofree gchar *why = block->reason_text != NULL && g_strcmp0(block->reason, AXIS_ACQUIRE_BLOCK_FAKE) == 0 ?
			g_strdup(block->reason_text) : block->reason_text != NULL ? g_strdup_printf("%c%s: %s", words != NULL ?
			g_ascii_toupper(words[0]) : 'O', words != NULL ? words + 1 : "n the blocklist", block->reason_text) :
			g_strdup_printf("%c%s.", words != NULL ? g_ascii_toupper(words[0]) : 'O', words != NULL ? words + 1 :
			"n the blocklist");
		HtmxTr *row = htmx_tr_new();
		HtmxTd *cell = htmx_td_new();
		HtmxForm *form = post_form(request, action);

		ADD(row, htmx_td_new_with_text(block->release_name));
		ADD(row, htmx_td_new_with_text(why));
		ADD(row, htmx_td_new_with_text(when));
		ADD(form, submit_button("Take it off the blocklist", NULL));
		ADD(cell, form);
		ADD(row, cell);
		ADD(body, row);
	}
	ADD(table, body);
	ADD(card, table);
	return card;
}

/* The label of "File these songs" for the answer @how (stage 4: among a
 * person's own songs, beside them or in the album's own folder). */
static const gchar *
file_held_label(const gchar *how)
{
	return g_strcmp0(how, "beside") == 0 ? "File these songs beside them" : g_strcmp0(how, "own") == 0 ?
		"File the album in its own folder" : "File these songs";
}

/* The answer @asked (a page's ?how=) when the question @code offers it,
 * else its first; %NULL for a question that is not of filing among a
 * person's songs, and when @asked is one it does not offer, *@wrong. */
static const gchar *
file_held_how(
	const gchar *code,
	const gchar *asked,
	gboolean    *wrong
){
	const gchar *first = NULL;
	const gchar *second = NULL;

	*wrong = FALSE;
	axis_music_hold_hows(code, &first, &second);
	if (asked == NULL || asked[0] == '\0')
		return first;
	if (g_strcmp0(asked, first) == 0)
		return first;
	if (g_strcmp0(asked, second) == 0)
		return second;
	*wrong = TRUE;
	return NULL;
}

/* (Stage 1c.)  The album's import waits for a person: what it asks, and
 * the answers.  A question a person answers by filing: "File these songs",
 * the card's one filled button, to a page that says what it does; (stage
 * 4) among a person's own songs, "File these songs beside them" and "File
 * the album in its own folder", as the question offers them, the first
 * filled and the second outlined.  One that
 * filing does not answer (a Music folder missing, a disk, a name taken):
 * "Retry the import", once what it says is put right.  "Refuse this
 * download", last, goes to the shared confirmation of Imports, which says
 * that the release goes on the blocklist and that its files are deleted;
 * a download that gave the library a file is never refused so, and the
 * card does not offer it. */
static HtmxNode *
hold_card(
	HtmxRequest *request,
	AlbumWork   *work
){
	const AxisAlbumFacts *facts = work->facts;
	HtmxNode *card = card_new("Waiting for you");

	htmx_element_set_id(HTMX_ELEMENT(card), "hold");
	ADD(card, axis_web_storage_text(NULL, facts->import_text != NULL ? facts->import_text :
		"Its download's import waits for a person."));
	if (work->admin) {
		g_autoptr(AxisWebActionRow) row = axis_web_action_row_new(request);
		g_autofree gchar *file = g_strdup_printf("/music/albums/%" G_GINT64_FORMAT "/file-held", work->id);
		g_autofree gchar *retry = g_strdup_printf("/music/albums/%" G_GINT64_FORMAT "/retry-held", work->id);
		g_autofree gchar *import = g_strdup_printf("/imports/%" G_GINT64_FORMAT, facts->import_id);
		g_autofree gchar *refuse = axis_web_imports_delete_path(facts->import_id, TRUE);
		g_autofree gchar *id = g_strdup_printf("%" G_GINT64_FORMAT, facts->import_id);
		gboolean answerable = axis_music_hold_answerable(facts->import_reason);
		const gchar *first = NULL;
		const gchar *second = NULL;
		g_autofree gchar *help = NULL;
		const gchar *refusal = facts->import_filed ? " Files of this download are in the library already, so Axis "
			"does not offer to refuse it." : answerable ? " Refuse this download puts its release on the album's "
			"blocklist, deletes the download with its files, and searches again." : " Or refuse this download: that "
			"puts its release on the album's blocklist, deletes the download with its files, and searches again.";

		axis_music_hold_hows(facts->import_reason, &first, &second);
		if (answerable && first != NULL && second != NULL)
			help = g_strdup_printf("File these songs beside them puts the songs named above into your folder, and File "
				"the album in its own folder puts them into the album's own folder; neither files a song that your "
				"folders named above have, and neither replaces a file.%s", refusal);
		else if (answerable && first != NULL)
			help = g_strdup_printf("%s puts the songs named above into %s, files none that your folders named above "
				"have, and replaces no file.%s", file_held_label(first), strcmp(first, "own") == 0 ? "the album's own folder" :
				"your folder", refusal);
		else if (answerable)
			help = g_strdup_printf("File these songs files the songs of this download that the album lacks, and "
				"replaces no file.%s", refusal);
		else
			help = g_strdup_printf("Axis cannot file this download as it is. Put right what it says, then retry the "
				"import.%s", refusal);
		ADD(card, axis_web_storage_text("help", help));
		if (answerable && first != NULL) {
			g_autofree gchar *one = g_strdup_printf("%s?how=%s", file, first);

			axis_web_action_row_link(row, AXIS_WEB_ACTION_MAIN, one, file_held_label(first));
			if (second != NULL) {
				g_autofree gchar *two = g_strdup_printf("%s?how=%s", file, second);

				axis_web_action_row_link(row, AXIS_WEB_ACTION_PLAIN, two, file_held_label(second));
			}
		} else if (answerable) {
			axis_web_action_row_link(row, AXIS_WEB_ACTION_MAIN, file, file_held_label(NULL));
		} else {
			HtmxNode *form = axis_web_action_row_post(row, AXIS_WEB_ACTION_MAIN, retry, "Retry the import");

			ADD(form, hidden("import", id));
		}
		axis_web_action_row_link(row, AXIS_WEB_ACTION_PLAIN, import, "Open the import");
		if (!facts->import_filed)
			axis_web_action_row_link(row, AXIS_WEB_ACTION_DANGER, refuse, "Refuse this download");
		ADD(card, axis_web_action_row_end(g_steal_pointer(&row)));
	}
	return card;
}

static HtmxResponse *
album_done(
	AxisMusic   *self,
	HtmxRequest *request,
	gpointer     data
){
	AlbumWork *work = data;
	g_autoptr(HtmxDiv) content = htmx_div_new();
	g_autofree gchar *reason = NULL;
	g_autofree gchar *released = NULL;
	g_autofree gchar *added = NULL;
	const AxisMetaMusicRelease *counted;
	AxisAlbumState state;
	HtmxNode *facts;
	HtmxDiv *head;
	HtmxDiv *words;

	if (work->error != NULL)
		return axis_web_internal_error(request, work->error);
	if (work->facts == NULL && work->fragment) {
		/* Removed while its page was open: the page is drawn again, and
		 * says so, rather than asked for every 3 seconds in vain. */
		HtmxResponse *response = htmx_response_new();

		htmx_response_set_content(response, "");
		htmx_response_set_content_type(response, "text/html; charset=utf-8");
		htmx_response_add_header(response, "Vary", "HX-Request, HX-History-Restore-Request");
		htmx_response_add_header(response, "HX-Refresh", "true");
		return response;
	}
	if (work->facts == NULL)
		return axis_web_error_respond(request, 404, "Not found", "There is no such album in Music.");
	if (work->fragment) {
		HtmxNode *block = fetching_block(work);
		HtmxResponse *response = htmx_response_new();
		g_autofree gchar *markup = htmx_element_render(HTMX_ELEMENT(block));

		htmx_response_set_content(response, markup);
		htmx_response_set_content_type(response, "text/html; charset=utf-8");
		htmx_response_add_header(response, "Vary", "HX-Request, HX-History-Restore-Request");
		/* The fetch ended: the page is drawn again, with what came. */
		if (!work->fetching)
			htmx_response_add_header(response, "HX-Refresh", "true");
		g_object_unref(block);
		return response;
	}
	state = axis_album_derive(work->facts, &reason);
	counted = counted_of(work);

	htmx_element_add_class(HTMX_ELEMENT(content), "title-page");
	/* Opened from the search results: back to them, at its card. */
	{
		HtmxNode *back = axis_web_back_line_new(request, work->facts->title_id);

		if (back != NULL)
			ADD(content, back);
	}
	{
		HtmxNode *notice = done_notice(request, choice_said(work));

		if (notice != NULL)
			ADD(content, notice);
	}
	head = htmx_div_new();
	htmx_element_add_class(HTMX_ELEMENT(head), "title-head");
	if (work->title != NULL)
		ADD(head, axis_web_meta_poster_new(work->title, work->poster, TRUE, 0));
	words = htmx_div_new();
	htmx_element_add_class(HTMX_ELEMENT(words), "title-words");
	{
		HtmxHeading *h1 = htmx_h1_new();
		HtmxBdi *name = htmx_bdi_new();

		htmx_node_set_text_content(HTMX_NODE(name), work->facts->title);
		ADD(h1, name);
		ADD(words, h1);
	}
	if (work->facts->artist != NULL) {
		HtmxP *by = htmx_p_new();

		htmx_element_add_class(HTMX_ELEMENT(by), "title-people");
		ADD(by, text_node(HTMX_NODE(htmx_span_new()), NULL, "by "));
		if (work->facts->artist_id > 0) {
			g_autofree gchar *href = artist_href(work->facts->artist_id);

			ADD(by, axis_web_browser_link(href, work->facts->artist));
		} else {
			ADD(by, text_node(HTMX_NODE(htmx_span_new()), NULL, work->facts->artist));
		}
		ADD(words, by);
	}
	{
		HtmxP *line = htmx_p_new();

		htmx_element_add_class(HTMX_ELEMENT(line), "state-line");
		ADD(line, state_badge(state));
		ADD(line, text_node(HTMX_NODE(htmx_span_new()), "state-reason", reason));
		ADD(words, line);
	}
	ADD(head, words);
	ADD(content, head);

	facts = axis_web_browser_facts_new();
	released = date_words(work->facts->release_date, work->facts->precision);
	axis_web_browser_fact(facts, "First released", released != NULL ? released : "Not known");
	if (work->title != NULL && work->title->album != NULL)
		axis_web_browser_fact(facts, "Kind", type_words(work->title->album->primary_type,
			work->title->album->secondary_types));
	if (counted != NULL) {
		g_autofree gchar *when = date_words(counted->date, counted->precision);
		g_autofree gchar *where = counted->country != NULL ? g_strdup_printf(" in %s", counted->country) : g_strdup("");
		g_autofree gchar *text = g_strdup_printf("%s%s%s, %d tracks%s", when != NULL ? "the release of " : "a release",
			when != NULL ? when : "", where, axis_meta_music_release_tracks(counted),
			counted->id == work->facts->chosen_release_id ? ", chosen by hand" : ", the reference release");

		axis_web_browser_fact(facts, "Songs counted against", text);
	}
	axis_web_browser_fact(facts, "Get this album", work->facts->get_missing ? "On" : "Off: Axis does not look for it");
	axis_web_browser_fact(facts, "Format profile", work->facts->profile);
	if (work->facts->root != NULL) {
		axis_web_browser_fact(facts, "Library folder", work->facts->root);
	} else if (!work->admin) {
		axis_web_browser_fact(facts, "Library folder", "None yet: an album can wait without one");
	} else if (work->folders != NULL && work->folders->len > 0) {
		axis_web_browser_fact_node(facts, "Library folder", words_with_link(HTMX_NODE(htmx_span_new()),
			"None yet: an album can wait without one. ", "#settings", "Choose one under Album settings", "."));
	} else {
		axis_web_browser_fact_node(facts, "Library folder", words_with_link(HTMX_NODE(htmx_span_new()),
			"None yet: an album can wait without one. ", axis_ready_item_href(AXIS_READY_MUSIC_ROOT),
			axis_ready_item_action(AXIS_READY_MUSIC_ROOT), ": open a disk under Storage and add a library folder "
			"whose \"What it holds\" is Music."));
	}
	added = axis_web_storage_format_time(work->facts->added_us, "");
	{
		const gchar *how = g_strcmp0(work->facts->added_how, "artist_list") == 0 ? "from the artist's list" :
			g_strcmp0(work->facts->added_how, "follow") == 0 ? "by a follow" :
			g_strcmp0(work->facts->added_how, "request") == 0 ? "by a request" :
			g_strcmp0(work->facts->added_how, "song") == 0 ? "for a song" : "by hand";
		g_autofree gchar *text = work->facts->added_by != NULL ? g_strdup_printf("%s, %s, by %s", added, how,
			work->facts->added_by) : g_strdup_printf("%s, %s", added, how);

		axis_web_browser_fact(facts, "Added", text);
	}
	if (work->untagged != NULL)
		axis_web_browser_fact(facts, "Tags", work->untagged);
	{
		HtmxNode *card = card_new("About this album");

		ADD(card, facts);
		/* Its row of actions: Album settings first (named for its card),
		 * Search now (the card's one filled button) and Search by hand when
		 * it can be searched for, the switch, and Remove last, apart. */
		if (work->admin) {
			g_autoptr(AxisWebActionRow) row = axis_web_action_row_new(request);
			g_autofree gchar *toggle = g_strdup_printf("/music/albums/%" G_GINT64_FORMAT "/switch", work->id);
			g_autofree gchar *remove = g_strdup_printf("/music/albums/%" G_GINT64_FORMAT "/remove", work->id);
			g_autofree gchar *search = g_strdup_printf("/music/albums/%" G_GINT64_FORMAT "/search", work->id);
			g_autofree gchar *manual = g_strdup_printf("/music/albums/%" G_GINT64_FORMAT "/manual", work->id);
			HtmxNode *form;

			axis_web_action_row_set_small(row);
			axis_web_action_row_link(row, AXIS_WEB_ACTION_PLAIN, "#settings", "Album settings");
			if (work->searches && work->facts->root_id != 0) {
				(void)axis_web_action_row_post(row, AXIS_WEB_ACTION_MAIN, search, "Search now");
				form = axis_web_action_row_post(row, AXIS_WEB_ACTION_PLAIN, manual, "Search by hand");
				ADD(form, hidden("level", "album"));
				ADD(form, hidden("item", "0"));
			}
			form = axis_web_action_row_post(row, AXIS_WEB_ACTION_PLAIN, toggle, axis_album_switch_label(work->facts));
			ADD(form, hidden("on", work->facts->get_missing ? "no" : "yes"));
			axis_web_action_row_link(row, AXIS_WEB_ACTION_DANGER, remove, "Remove");
			ADD(card, axis_web_action_row_end(g_steal_pointer(&row)));
		}
		ADD(content, card);
	}
	if (axis_music_album_held(work->facts))
		ADD(content, hold_card(request, work));
	ADD(content, search_card(work));
	if (work->admin && work->searches)
		ADD(content, blocklist_card(request, work));
	ADD(content, tracks_card(request, work, counted));
	if (work->tags != NULL)
		ADD(content, axis_music_web_tags_card(self, request, work->tags, FALSE));
	if (work->tags != NULL && work->admin)
		ADD(content, axis_music_web_move_card(request, AXIS_MUSIC_MOVE_SCOPE_ALBUM, work->id));
	ADD(content, releases_card(request, work));
	if (work->admin)
		ADD(content, settings_card(request, work));
	{
		HtmxNode *card = card_new("History");

		htmx_element_set_id(HTMX_ELEMENT(card), "history");
		if (work->events == NULL || work->events->len == 0)
			ADD(card, axis_web_storage_text(NULL, "Nothing yet."));
		else
			ADD(card, history_table(work->events, FALSE));
		ADD(content, card);
	}
	ADD(content, music_attribution("release-group", work->facts->mbid, work->facts->poster_ref != NULL));
	return axis_web_page_respond(request, work->facts->title, HTMX_NODE(content));
}

static HtmxResponse *
handle_album(HtmxRequest *request, GHashTable *params, gpointer user_data)
{
	AlbumWork *work;
	gint64 id = param_id(params);

	if (id <= 0)
		return axis_web_error_respond(request, 404, "Not found", "There is nothing at this address.");
	work = g_new0(AlbumWork, 1);
	work->id = id;
	work->admin = axis_web_request_is_admin(request);
	return axis_music_web_dispatch(user_data, request, album_run, album_done, work, album_work_free);
}

/* The part polled while its releases are fetched: what is stored, nothing
 * queued or asked, whoever asks. */
static HtmxResponse *
handle_album_fetching(HtmxRequest *request, GHashTable *params, gpointer user_data)
{
	AlbumWork *work;
	gint64 id = param_id(params);

	if (id <= 0)
		return axis_web_error_respond(request, 404, "Not found", "There is nothing at this address.");
	work = g_new0(AlbumWork, 1);
	work->id = id;
	work->admin = FALSE;
	work->fragment = TRUE;
	return axis_music_web_dispatch(user_data, request, album_run, album_done, work, album_work_free);
}

/* ── Removing an album: what it does, first ─────────────────────── */

static void
confirm_run(
	AxisMusic *self,
	gpointer   data
){
	AlbumWork *work = data;

	(void)axis_music_get(self, work->id, &work->facts, &work->error);
}

/* Remove's page: the album, and what Remove and recycle its files would
 * move (its files, for the sentence and the second button). */
static void
remove_page_run(
	AxisMusic *self,
	gpointer   data
){
	AlbumWork *work = data;

	g_autofree gchar *where = g_strdup_printf("a.album_id = %" G_GINT64_FORMAT " AND " AXIS_LIBRARY_RENAMES_OPEN, work->id);

	if (axis_music_get(self, work->id, &work->facts, &work->error) && work->facts != NULL &&
	    axis_music_removal_read(self, work->id, &work->removal, &work->error))
		(void)axis_library_renames_list(self->pool, NULL, 0, where, &work->renames, &work->error);
}

static HtmxResponse *
remove_page_done(
	AxisMusic   *self,
	HtmxRequest *request,
	gpointer     data
){
	AlbumWork *work = data;
	g_autoptr(HtmxDiv) content = htmx_div_new();
	g_autofree gchar *back = NULL;
	g_autofree gchar *action = NULL;
	g_autofree gchar *outcome = NULL;
	g_autofree gchar *files = NULL;
	gboolean for_good;
	guint n;

	if (work->error != NULL)
		return axis_web_internal_error(request, work->error);
	if (work->facts == NULL || work->removal == NULL)
		return axis_web_error_respond(request, 404, "Not found", "There is no such album in Music.");
	back = album_href(work->id);
	action = g_strdup_printf("/music/albums/%" G_GINT64_FORMAT "/remove", work->id);
	ADD(content, heading(1, "Remove this album?"));
	/* Its files stay where they are, in the folders named; the second
	 * button, Remove and recycle its files, moves them to the recycle folder
	 * from a page of its own (axis-music-remove.c).  A download sent for it
	 * stays at its client, unfollowed: the page names it, and says that
	 * adding the album again downloads it again, since nothing then ties
	 * that download to the album. */
	n = work->removal->files;
	for_good = work->removal->retention_s == 0;
	if (n > 0) {
		g_autofree gchar *where = axis_music_names_said(work->removal->folders, 5);

		files = g_strdup_printf("Its %u audio file%s stay%s where %s %s, in %s%s", n, n == 1 ? "" : "s", n == 1 ? "s" : "",
			n == 1 ? "it" : "they", n == 1 ? "is" : "are", where, work->removal->originals == NULL ? ": nothing is deleted." :
			".");
	} else {
		files = g_strdup(work->removal->originals == NULL ? "It has no files in a library, so nothing is deleted." :
			"It has no files in a library.");
	}
	if (work->facts->grab_id != 0 && work->facts->grab_queued && !work->facts->grab_completed) {
		outcome = g_strdup_printf("%s is removed from Music: Axis stops looking after it. The folder that was chosen for it "
			"on Soulseek is not downloading yet, and Axis does not ask for it any more. %s Its details stay known, and its "
			"history keeps its name. You can add it again later; no follow of an artist adds it again.",
			work->facts->title, files);
	} else if (work->facts->grab_id != 0) {
		const gchar *release = work->facts->grab_release != NULL ? work->facts->grab_release : "its release";

		outcome = g_strdup_printf("%s is removed from Music: Axis stops looking after it. Its download, %s, %s, and "
			"Axis no longer follows it or imports anything of it. If you add the album again later, Axis searches for "
			"it and downloads it again. No follow of an artist adds it again. %s Its details stay known, and its "
			"history keeps its name.", work->facts->title,
			release, work->facts->grab_completed ? "has finished and stays where its download client put it" :
			"was sent already and stays at its download client", files);
	} else {
		outcome = g_strdup_printf("%s is removed from Music: Axis stops looking after it. %s Its details stay known, "
			"and its history keeps its name. You can add it again later; no follow of an artist adds it again.",
			work->facts->title, files);
	}
	ADD(content, axis_web_storage_text(NULL, outcome));
	if (work->removal->originals != NULL)
		ADD(content, axis_web_storage_text("notice", work->removal->originals));
	if (work->renames->len > 0)
		ADD(content, axis_web_renames_remove_card(work->renames, FALSE, "album", "If you remove this album, these files stay as they are, and the record of "
			"which file is which goes with the album. Copy this list first if you still need it."));
	if (n > 0)
		ADD(content, axis_web_storage_text(NULL, for_good ? "To remove it and delete those files for good as well, "
			"select Remove and delete its files for good: the recycle folder keeps nothing now "
			"(import.recycle_retention is 0). Its own page says what goes and what stays before anything is moved." :
			"To remove it and move those files to the recycle folder of their disk as well, select Remove and recycle "
			"its files. Its own page says what goes and what stays before anything is moved."));
	{
		g_autoptr(AxisWebActionRow) row = axis_web_action_row_new(request);
		HtmxNode *form;

		axis_web_action_row_link(row, AXIS_WEB_ACTION_PLAIN, back, "Keep it, and go back to the album");
		form = axis_web_action_row_post(row, AXIS_WEB_ACTION_DANGER, action, "Remove");
		ADD(form, hidden("confirm", "yes"));
		if (n > 0) {
			g_autofree gchar *recycle = g_strdup_printf("/music/albums/%" G_GINT64_FORMAT "/remove-files", work->id);

			axis_web_action_row_link(row, AXIS_WEB_ACTION_DANGER, recycle, for_good ?
				"Remove and delete its files for good" : "Remove and recycle its files");
		}
		ADD(content, axis_web_action_row_end(g_steal_pointer(&row)));
	}
	return axis_web_page_respond(request, "Remove this album?", HTMX_NODE(content));
}

/* "File these songs": what it does, then the post (ACT_FILE_HELD).  The
 * page names the import it answers, and the post refuses one that is not
 * the album's question any more. */
static HtmxResponse *
file_held_done(
	AxisMusic   *self,
	HtmxRequest *request,
	gpointer     data
){
	AlbumWork *work = data;
	g_autoptr(HtmxDiv) content = htmx_div_new();
	g_autofree gchar *back = NULL;
	g_autofree gchar *action = NULL;
	g_autofree gchar *import = NULL;
	g_autofree gchar *outcome = NULL;
	g_autofree gchar *question = NULL;
	g_autofree gchar *title = NULL;
	const gchar *label;
	const gchar *how;
	gboolean wrong = FALSE;
	HtmxResponse *response;
	HtmxForm *form;

	(void)self;
	if (work->error != NULL)
		return axis_web_internal_error(request, work->error);
	if (work->facts == NULL)
		return axis_web_error_respond(request, 404, "Not found", "There is no such album in Music.");
	back = g_strdup_printf("/music/albums/%" G_GINT64_FORMAT "#hold", work->id);
	if (!axis_music_album_held(work->facts) || !axis_music_hold_answerable(work->facts->import_reason)) {
		g_autoptr(HtmxDiv) gone = htmx_div_new();
		HtmxP *line = htmx_p_new();

		ADD(gone, heading(1, "Nothing to file"));
		ADD(gone, axis_web_storage_text(NULL, "No download of this album waits for you to file its songs any more."));
		ADD(line, axis_web_browser_link(back, "Go back to the album"));
		ADD(gone, line);
		response = axis_web_page_respond(request, "Nothing to file", HTMX_NODE(gone));
		htmx_response_set_status(response, 409);
		return response;
	}
	how = file_held_how(work->facts->import_reason, work->how != NULL ? work->how :
		htmx_request_get_query_param(request, "how"), &wrong);
	if (wrong)
		return axis_web_error_respond(request, 404, "Not found", "The download's question does not offer that answer.");
	action = g_strdup_printf("/music/albums/%" G_GINT64_FORMAT "/file-held", work->id);
	import = g_strdup_printf("%" G_GINT64_FORMAT, work->facts->import_id);
	question = axis_import_question_token(work->facts->import_reason, work->facts->import_text);
	label = file_held_label(how);
	title = g_strdup_printf("%s?", label);
	ADD(content, heading(1, title));
	/* (Shown again: the question changed between the page and the post.) */
	if (work->changed)
		ADD(content, axis_web_storage_text("notice", "The download's question changed since the page was shown. "
			"Nothing was filed: read it again below."));
	ADD(content, axis_web_storage_text(NULL, work->facts->import_text != NULL ? work->facts->import_text : ""));
	if (g_strcmp0(how, "beside") == 0)
		/* (Stage 4: what the question above names is what is done, there.) */
		outcome = g_strdup_printf("Axis files the songs of %s that the question above says it files, into the folder "
			"of yours that it names for File these songs beside them, at the names the naming setting gives them, and "
			"records them on %s. It skips every song that your folders named above have, and every song that a file "
			"there it cannot tell could be, so it files no second copy of a song in those folders, and it replaces no "
			"file: a name that is taken stays as it is, and that song is not filed. Before it files anything it reads "
			"your folders again; when one was renamed, moved or removed, or holds songs Axis has not read, nothing is "
			"filed and the import waits for you again, saying why. The release "
			"is not put on the blocklist. Afterwards the download is removed from its client as after any import. "
			"Axis keeps searching for the songs the album still lacks.", work->facts->grab_release != NULL ?
			work->facts->grab_release : "the download", work->facts->title);
	else if (g_strcmp0(how, "own") == 0)
		outcome = g_strdup_printf("Axis files the songs of %s that the question above says it files, into the "
			"album's own folder that it names for File the album in its own folder, which it makes when it is not "
			"there, at the names the naming setting gives them, and records them on %s. Your folders stay as they "
			"are. It skips every song that your folders named above have, and every song that a file there it cannot "
			"tell could be, so it files no second copy of a song in those folders, and it replaces no file. Before it "
			"files anything it reads your folders again; when one was renamed, moved or removed, or holds songs Axis "
			"has not read, nothing is filed and the import waits for you again, saying why. The release is not put on "
			"the blocklist. Afterwards the download is removed from its "
			"client as after any import. Axis keeps searching for the songs the album still lacks.",
			work->facts->grab_release != NULL ? work->facts->grab_release : "the download", work->facts->title);
	else
		outcome = g_strdup_printf("Axis files the songs of %s that %s lacks in its folder in the Music library, at "
			"the names the naming setting gives them, and records them on the album. It replaces no file, and the "
			"release is not put on the blocklist. A file of a song the album has already stays with the download. "
			"Afterwards the download is removed from its client as after any import. Axis keeps searching for the "
			"songs the album still lacks.", work->facts->grab_release != NULL ? work->facts->grab_release :
			"the download", work->facts->title);
	ADD(content, axis_web_storage_text(NULL, outcome));
	form = post_form(request, action);
	ADD(form, hidden("confirm", "yes"));
	ADD(form, hidden("import", import));
	ADD(form, hidden("question", question));
	if (how != NULL)
		ADD(form, hidden("how", how));
	ADD(form, submit_button(label, NULL));
	ADD(content, form);
	{
		HtmxP *line = htmx_p_new();

		ADD(line, axis_web_browser_link(back, "Keep it waiting, and go back to the album"));
		ADD(content, line);
	}
	response = axis_web_page_respond(request, title, HTMX_NODE(content));
	if (work->changed)
		htmx_response_set_status(response, 409);
	return response;
}

static HtmxResponse *
handle_file_held_page(HtmxRequest *request, GHashTable *params, gpointer user_data)
{
	AlbumWork *work;
	gint64 id = param_id(params);

	if (id <= 0)
		return axis_web_error_respond(request, 404, "Not found", "There is nothing at this address.");
	work = g_new0(AlbumWork, 1);
	work->id = id;
	work->admin = TRUE;
	return axis_music_web_dispatch(user_data, request, confirm_run, file_held_done, work, album_work_free);
}

static HtmxResponse *
handle_remove_page(HtmxRequest *request, GHashTable *params, gpointer user_data)
{
	AlbumWork *work;
	gint64 id = param_id(params);

	if (id <= 0)
		return axis_web_error_respond(request, 404, "Not found", "There is nothing at this address.");
	work = g_new0(AlbumWork, 1);
	work->id = id;
	work->admin = TRUE;
	return axis_music_web_dispatch(user_data, request, remove_page_run, remove_page_done, work, album_work_free);
}

/* ── Adding music ───────────────────────────────────────────────── */

/*
 * The page shows at once what Axis has stored that matches, and asks
 * MusicBrainz for the artists and for the albums behind it, each a part of
 * its own with a line that says how it stands (web/axis-web-music-ask.h).
 * When an answer comes, what it found takes the place of the stored matches,
 * with those of them that it does not name after it: nothing that a person
 * saw goes away.
 */
typedef enum
{
	ADD_ARTISTS,
	ADD_ALBUMS,
	ADD_PARTS
} AddPart;

/* The choices beside the albums: what is chosen goes with the albums' part,
 * so that it stays chosen when the albums come. */
#define ADD_CHOICES "#add-profile, #add-root"

typedef struct
{
	gchar                *query;
	gboolean              too_long;
	gboolean              fragment;	/* one part alone, asked for by the page itself */
	AddPart               part;	/* ... which */
	AxisMetaMusicAskHow   how;
	gboolean              waits;	/* read without script: held for the answers */
	gint64                profile_id;	/* chosen on the page so far; 0: the default */
	gint64                root_id;	/* the same; -1: not chosen */
	const AxisMetaProviderInfo *provider;
	AxisMetaMusicAsk     *asks[ADD_PARTS];	/* nullable */
	AxisMetaMusicAskState states[ADD_PARTS];
	GPtrArray            *stored_artists;
	GPtrArray            *stored_titles;
	GPtrArray            *artists;	/* AxisMetaMusicArtist, borrowed: those shown */
	GPtrArray            *titles;	/* AxisMetaTitle, borrowed: those shown */
	GHashTable           *with_albums;	/* artist id -> how many of their albums are in Music */
	GPtrArray            *posters;	/* gchar * (nullable), one per title */
	GHashTable           *albums;	/* title id -> AxisAlbumFacts, managed already */
	GPtrArray            *profiles;
	GPtrArray            *folders;
	GError               *error;
} AddWork;

static void
add_work_free(gpointer data)
{
	AddWork *work = data;
	guint k;

	g_free(work->query);
	for (k = 0; k < ADD_PARTS; k++)
		axis_meta_music_ask_unref(work->asks[k]);
	g_clear_pointer(&work->artists, g_ptr_array_unref);
	g_clear_pointer(&work->titles, g_ptr_array_unref);
	g_clear_pointer(&work->stored_artists, g_ptr_array_unref);
	g_clear_pointer(&work->stored_titles, g_ptr_array_unref);
	g_clear_pointer(&work->with_albums, g_hash_table_unref);
	g_clear_pointer(&work->posters, g_ptr_array_unref);
	g_clear_pointer(&work->albums, g_hash_table_unref);
	g_clear_pointer(&work->profiles, g_ptr_array_unref);
	g_clear_pointer(&work->folders, g_ptr_array_unref);
	g_clear_error(&work->error);
	g_free(work);
}

static gboolean
add_wants(
	const AddWork *work,
	AddPart        part
){
	return !work->fragment || work->part == part;
}

/* The artists shown: MusicBrainz's when they came, then the stored ones it
 * did not name. */
static void
add_artists_run(
	AxisMusic   *self,
	AddWork     *work,
	const gchar *words
){
	const AxisMetaMusicAsk *ask = work->asks[ADD_ARTISTS];
	g_autoptr(GHashTable) named = g_hash_table_new(g_int64_hash, g_int64_equal);
	g_autoptr(GArray) ids = g_array_new(FALSE, FALSE, sizeof(gint64));
	guint i;

	if (!axis_meta_music_find_stored_artists(self->meta, words, ADD_STORED_ARTISTS, &work->stored_artists,
	        &work->error))
		return;
	work->artists = g_ptr_array_new();
	if (ask != NULL && work->states[ADD_ARTISTS] == AXIS_META_MUSIC_ASK_FOUND)
		g_ptr_array_extend(work->artists, ask->artists, NULL, NULL);
	g_ptr_array_extend(work->artists, work->stored_artists, NULL, NULL);
	for (i = 0; i < work->artists->len; ) {
		AxisMetaMusicArtist *artist = g_ptr_array_index(work->artists, i);

		if (artist->id <= 0 || !g_hash_table_add(named, &artist->id)) {
			g_ptr_array_remove_index(work->artists, i);
			continue;
		}
		g_array_append_val(ids, artist->id);
		i++;
	}
	(void)axis_music_count_of_artists(self, ids, &work->with_albums, &work->error);
}

/* Whether one of @title's credited names holds @words, case aside. */
static gboolean
credits_name(
	const AxisMetaTitle *title,
	const gchar         *words
){
	g_autofree gchar *line = title->album != NULL ? axis_meta_music_credit_line(title->album->credits) : NULL;
	g_autofree gchar *folded = line != NULL ? g_utf8_casefold(line, -1) : NULL;
	g_autofree gchar *wanted = g_utf8_casefold(words, -1);

	return folded != NULL && strstr(folded, wanted) != NULL;
}

/* The albums shown, in the same way; @artist (nullable): by that artist. */
static void
add_albums_run(
	AxisMusic   *self,
	AddWork     *work,
	const gchar *artist,
	const gchar *words
){
	const AxisMetaMusicAsk *ask = work->asks[ADD_ALBUMS];
	g_autoptr(GHashTable) named = g_hash_table_new(g_int64_hash, g_int64_equal);
	g_autoptr(GArray) ids = g_array_new(FALSE, FALSE, sizeof(gint64));
	guint i;

	if (!axis_music_profiles(self, &work->profiles, &work->error) ||
	    !axis_music_folders(self, &work->folders, &work->error) ||
	    !axis_meta_music_find_stored_albums(self->meta, words, ADD_STORED_ALBUMS, &work->stored_titles, &work->error))
		return;
	for (i = work->stored_titles->len; artist != NULL && i > 0; i--) {
		if (!credits_name(g_ptr_array_index(work->stored_titles, i - 1), artist))
			g_ptr_array_remove_index(work->stored_titles, i - 1);
	}
	work->titles = g_ptr_array_new();
	if (ask != NULL && work->states[ADD_ALBUMS] == AXIS_META_MUSIC_ASK_FOUND && ask->answer.titles != NULL)
		g_ptr_array_extend(work->titles, ask->answer.titles, NULL, NULL);
	g_ptr_array_extend(work->titles, work->stored_titles, NULL, NULL);
	work->posters = g_ptr_array_new_with_free_func(g_free);
	for (i = 0; i < work->titles->len; ) {
		AxisMetaTitle *title = g_ptr_array_index(work->titles, i);

		if (title->id > 0 && !g_hash_table_add(named, &title->id)) {
			g_ptr_array_remove_index(work->titles, i);
			continue;
		}
		if (title->id > 0)
			g_array_append_val(ids, title->id);
		g_ptr_array_add(work->posters, axis_meta_artwork_find(self->meta, axis_meta_title_poster_provider(title),
			title->poster_ref, AXIS_META_ART_POSTER_SMALL, TRUE));
		i++;
	}
	(void)axis_music_find_titles(self, ids, &work->albums, &work->error);
}

static void
add_run(
	AxisMusic *self,
	gpointer   data
){
	AddWork *work = data;
	g_autofree gchar *artist = NULL;
	g_autofree gchar *album = NULL;
	const gchar *words[ADD_PARTS];
	const gint64 until = g_get_monotonic_time() + (work->waits ? (gint64)axis_music_page_wait_ms(self) * 1000 : 0);
	guint k;

	work->provider = axis_music_provider(self);
	if (work->query == NULL || work->provider == NULL)
		return;
	/* "Bo Sample - Copperfen Nights" is the artist and the album: the
	 * artists are found by the artist's words; anything else is one search
	 * of both. */
	axis_meta_music_split_query(work->query, &artist, &album);
	words[ADD_ARTISTS] = artist != NULL ? artist : work->query;
	words[ADD_ALBUMS] = work->query;
	/* Both begin before either is waited for. */
	for (k = 0; k < ADD_PARTS; k++) {
		if (add_wants(work, k))
			work->asks[k] = axis_meta_music_ask(self->meta, k == ADD_ARTISTS ? AXIS_META_MUSIC_ASK_ARTISTS :
				AXIS_META_MUSIC_ASK_ALBUMS, words[k], work->how, 0, &work->states[k]);
	}
	for (k = 0; k < ADD_PARTS && work->waits; k++) {
		const gint64 left = until - g_get_monotonic_time();
		AxisMetaMusicAsk *ask;

		if (work->asks[k] == NULL || axis_meta_music_ask_ended(work->states[k]))
			continue;
		ask = axis_meta_music_ask(self->meta, k == ADD_ARTISTS ? AXIS_META_MUSIC_ASK_ARTISTS :
			AXIS_META_MUSIC_ASK_ALBUMS, words[k], AXIS_META_MUSIC_ASK_POLL, (guint)(MAX(left, 0) / 1000),
			&work->states[k]);
		axis_meta_music_ask_unref(work->asks[k]);
		work->asks[k] = ask;
	}
	/* A part changes nothing but its line until something was found. */
	if (work->fragment && (work->asks[work->part] == NULL || work->states[work->part] != AXIS_META_MUSIC_ASK_FOUND))
		return;
	if (add_wants(work, ADD_ARTISTS))
		add_artists_run(self, work, words[ADD_ARTISTS]);
	if (work->error == NULL && add_wants(work, ADD_ALBUMS))
		add_albums_run(self, work, artist, album);
}

/* "by Bo Sample" and "Album, 2019" under an album's name. */
static HtmxNode *
album_lines(const AxisMetaTitle *title)
{
	HtmxDiv *lines = htmx_div_new();
	g_autofree gchar *by = title->album != NULL ? axis_meta_music_credit_line(title->album->credits) : NULL;

	if (by != NULL) {
		g_autofree gchar *text = g_strdup_printf("by %s", by);

		ADD(lines, axis_web_storage_text("card-people", text));
	}
	if (title->album != NULL && title->album->disambiguation != NULL)
		ADD(lines, axis_web_storage_text("help", title->album->disambiguation));
	return HTMX_NODE(lines);
}

/* @element asked for again at @href every 2 seconds, and put in its own
 * place, for as long as the answer says so too. */
static void
poll_part(
	HtmxElement *element,
	const gchar *href
){
	htmx_element_set_attribute(element, "hx-get", href);
	htmx_element_set_attribute(element, "hx-trigger", "every 2s");
	htmx_element_set_attribute(element, "hx-swap", "outerHTML");
}

/* A part of a page alone, for htmx. */
static HtmxResponse *
part_respond(HtmxNode *part)
{
	HtmxResponse *response = htmx_response_new();
	g_autofree gchar *markup = htmx_element_render(HTMX_ELEMENT(part));

	htmx_response_set_content(response, markup);
	htmx_response_set_content_type(response, "text/html; charset=utf-8");
	htmx_response_add_header(response, "Vary", "HX-Request, HX-History-Restore-Request");
	return response;
}

/* The line of @part: how MusicBrainz's answer stands. */
static HtmxNode *
add_line(
	const AddWork *work,
	AddPart        part
){
	const gchar *const fields[] = { "q", work->query, "part", part == ADD_ARTISTS ? "artists" : "albums", NULL };
	const AxisWebMusicAskPart line = {
		part == ADD_ARTISTS ? "music-add-artists-ask" : "music-add-albums-ask",
		part == ADD_ARTISTS ? "artists" : "albums",
		"/music/add/results", "/music/add", fields, part == ADD_ALBUMS ? ADD_CHOICES : NULL
	};

	return axis_web_music_ask_line(&line, work->asks[part], work->states[part]);
}

/* What is shown while MusicBrainz has not answered is Axis's own. */
static void
add_stored_words(
	const AddWork *work,
	AddPart        part,
	HtmxNode      *found,
	guint          n
){
	if (n > 0 && work->states[part] != AXIS_META_MUSIC_ASK_FOUND)
		ADD(found, axis_web_storage_text("help", part == ADD_ARTISTS ? "Axis has stored these artists already:" :
			"Axis has stored these albums already:"));
}

/* The artists found, each with what tells it from another of its name and
 * how many of its albums are in Music. */
static HtmxNode *
add_artists_found(const AddWork *work)
{
	HtmxDiv *found = htmx_div_new();
	HtmxUl *list;
	guint i;

	htmx_element_set_id(HTMX_ELEMENT(found), "music-add-artists-found");
	add_stored_words(work, ADD_ARTISTS, HTMX_NODE(found), work->artists->len);
	if (work->artists->len == 0) {
		if (work->states[ADD_ARTISTS] == AXIS_META_MUSIC_ASK_FOUND)
			ADD(found, axis_web_storage_text("no-results", "No artist of that name."));
		return HTMX_NODE(found);
	}
	list = htmx_ul_new();
	htmx_element_add_class(HTMX_ELEMENT(list), "music-artists");
	for (i = 0; i < work->artists->len; i++) {
		const AxisMetaMusicArtist *artist = g_ptr_array_index(work->artists, i);
		const guint n = GPOINTER_TO_UINT(g_hash_table_lookup(work->with_albums, &artist->id));
		g_autofree gchar *href = artist_href(artist->id);
		HtmxLi *item = htmx_li_new();

		ADD(item, artist_name_node(artist->name, artist->disambiguation, href));
		if (n > 0) {
			g_autofree gchar *text = n == 1 ? g_strdup("1 album in Music") : g_strdup_printf("%u albums in Music", n);

			ADD(item, axis_web_browser_badge(text, NULL));
		}
		ADD(list, item);
	}
	ADD(found, list);
	return HTMX_NODE(found);
}

/* The albums found: one form for them all, the choices once and an Add on
 * each card. */
static HtmxNode *
add_albums_found(
	HtmxRequest   *request,
	const AddWork *work
){
	HtmxDiv *found = htmx_div_new();
	HtmxForm *form;
	HtmxDiv *choices;
	HtmxDiv *grid;
	guint i;

	htmx_element_set_id(HTMX_ELEMENT(found), "music-add-albums-found");
	if (work->titles->len == 0) {
		if (work->states[ADD_ALBUMS] == AXIS_META_MUSIC_ASK_FOUND) {
			g_autofree gchar *text = g_strdup_printf("No album matches \"%s\". Check the spelling, or try the artist's "
				"name.", work->query);

			ADD(found, axis_web_storage_text("no-results", text));
		}
		return HTMX_NODE(found);
	}
	add_stored_words(work, ADD_ALBUMS, HTMX_NODE(found), work->titles->len);
	form = post_form(request, "/music/albums");
	choices = htmx_div_new();
	grid = htmx_div_new();
	htmx_element_set_id(HTMX_ELEMENT(form), "music-add");
	htmx_element_add_class(HTMX_ELEMENT(choices), "inline-form");
	ADD(choices, profile_field(work->profiles, work->profile_id, "add-profile"));
	ADD(choices, folder_field(work->folders, work->root_id, "add-root"));
	ADD(form, choices);
	htmx_element_add_class(HTMX_ELEMENT(grid), "title-grid");
	for (i = 0; i < work->titles->len; i++) {
		const AxisMetaTitle *title = g_ptr_array_index(work->titles, i);
		const gchar *poster = g_ptr_array_index(work->posters, i);
		const AxisAlbumFacts *managed = title->id > 0 ? g_hash_table_lookup(work->albums, &title->id) : NULL;
		const gchar *kind = type_words(title->album != NULL ? title->album->primary_type : NULL,
			title->album != NULL ? title->album->secondary_types : NULL);
		g_autofree gchar *line = title->year > 0 ? g_strdup_printf("%s, %d", kind, title->year) : g_strdup(kind);
		g_autofree gchar *href = NULL;
		HtmxNode *corner = NULL;

		if (managed != NULL) {
			corner = state_mark_link(managed);
			href = album_href(managed->id);
		} else if (title->id > 0) {
			g_autofree gchar *value = g_strdup_printf("%" G_GINT64_FORMAT, title->id);
			g_autofree gchar *aria = g_strdup_printf("Add %s", title->title);
			HtmxButton *button = htmx_button_new_submit();

			htmx_node_set_text_content(HTMX_NODE(button), "Add");
			htmx_element_set_attribute(HTMX_ELEMENT(button), "name", "title");
			htmx_element_set_attribute(HTMX_ELEMENT(button), "value", value);
			htmx_element_set_attribute(HTMX_ELEMENT(button), "aria-label", aria);
			htmx_element_add_class(HTMX_ELEMENT(button), "button-small");
			corner = HTMX_NODE(button);
		}
		ADD(grid, axis_web_meta_card_new_full(title, poster, corner, FALSE, href, line, album_lines(title)));
	}
	ADD(form, grid);
	ADD(found, form);
	return HTMX_NODE(found);
}

static HtmxResponse *
add_done(
	AxisMusic   *self,
	HtmxRequest *request,
	gpointer     data
){
	AddWork *work = data;
	g_autoptr(HtmxDiv) content = htmx_div_new();
	HtmxForm *search;

	if (work->fragment) {
		HtmxNode *found = NULL;

		if (work->query == NULL)
			return axis_web_error_respond(request, 404, "Not found", "There is nothing at this address.");
		if (work->error != NULL)
			return axis_web_internal_error(request, work->error);
		if (work->asks[work->part] != NULL && axis_web_music_ask_seen(request, work->states[work->part]))
			return axis_web_music_ask_respond(NULL, NULL);
		if (work->artists != NULL)
			found = add_artists_found(work);
		else if (work->titles != NULL)
			found = add_albums_found(request, work);
		return axis_web_music_ask_respond(add_line(work, work->part), found);
	}
	if (work->error != NULL)
		return axis_web_internal_error(request, work->error);
	htmx_element_add_class(HTMX_ELEMENT(content), "music-find");
	ADD(content, heading(1, "Add music"));
	ADD(content, axis_web_page_intro("Find an artist or an album by its name, and add the album; an artist's page "
		"lists all of its albums, to add the ones you tick. \"Bo Sample - Copperfen Nights\" finds that album of that "
		"artist. An album is the album itself, whatever its edition: you can choose an edition on its page."));
	search = htmx_form_new();
	htmx_element_set_attribute(HTMX_ELEMENT(search), "method", "get");
	htmx_element_set_attribute(HTMX_ELEMENT(search), "action", "/music/add");
	htmx_element_set_attribute(HTMX_ELEMENT(search), "role", "search");
	htmx_element_add_class(HTMX_ELEMENT(search), "inline-form");
	{
		HtmxDiv *field = htmx_div_new();
		HtmxInput *box = htmx_input_new(HTMX_INPUT_SEARCH);
		HtmxLabel *label = htmx_label_new_for("music-q");

		htmx_element_add_class(HTMX_ELEMENT(field), "field");
		htmx_node_set_text_content(HTMX_NODE(label), "Artist or album");
		ADD(field, label);
		htmx_element_set_id(HTMX_ELEMENT(box), "music-q");
		htmx_input_set_name(box, "q");
		htmx_element_set_attribute(HTMX_ELEMENT(box), "maxlength", "200");
		if (work->query != NULL)
			htmx_input_set_value(box, work->query);
		ADD(field, box);
		ADD(search, field);
	}
	ADD(search, submit_button("Find", "button-primary"));
	ADD(search, axis_web_music_ask_wait_field());
	ADD(content, search);

	if (work->too_long) {
		ADD(content, axis_web_storage_text("notice notice-warning", "That search is too long."));
		return axis_web_page_respond(request, "Add music", HTMX_NODE(content));
	}
	if (work->query == NULL)
		return axis_web_page_respond(request, "Add music", HTMX_NODE(content));
	if (work->provider == NULL) {
		ADD(content, axis_web_storage_text("notice notice-warning", "No provider of music details is set up, so "
			"nothing can be found."));
		return axis_web_page_respond(request, "Add music", HTMX_NODE(content));
	}

	ADD(content, heading(2, "Artists"));
	ADD(content, add_line(work, ADD_ARTISTS));
	ADD(content, add_artists_found(work));
	ADD(content, heading(2, "Albums"));
	ADD(content, add_line(work, ADD_ALBUMS));
	ADD(content, add_albums_found(request, work));
	ADD(content, music_attribution(NULL, NULL, TRUE));
	return axis_web_page_respond(request, "Add music", HTMX_NODE(content));
}

static HtmxResponse *
start_add(
	HtmxRequest *request,
	gpointer     user_data,
	gboolean     fragment
){
	AddWork *work = g_new0(AddWork, 1);
	const gchar *raw = htmx_request_get_query_param(request, "q");
	const gchar *root = htmx_request_get_query_param(request, "root");

	work->fragment = fragment;
	work->part = g_strcmp0(htmx_request_get_query_param(request, "part"), "albums") == 0 ? ADD_ALBUMS : ADD_ARTISTS;
	work->how = axis_web_music_ask_how(request, fragment);
	work->waits = !fragment && axis_web_music_ask_waits(request);
	work->profile_id = number_of(htmx_request_get_query_param(request, "profile"));
	work->root_id = root != NULL ? number_of(root) : -1;
	if (raw != NULL && (strlen(raw) > MAX_QUERY_BYTES || !g_utf8_validate(raw, -1, NULL))) {
		work->too_long = TRUE;
	} else {
		work->query = axis_meta_query_clean(raw);
		if (work->query != NULL && g_utf8_strlen(work->query, -1) < 2)
			g_clear_pointer(&work->query, g_free);
	}
	return axis_music_web_dispatch(user_data, request, add_run, add_done, work, add_work_free);
}

static HtmxResponse *
handle_add_page(HtmxRequest *request, GHashTable *params, gpointer user_data)
{
	return start_add(request, user_data, FALSE);
}

/* One part, looked for while MusicBrainz is asked, or Try again. */
static HtmxResponse *
handle_add_results(HtmxRequest *request, GHashTable *params, gpointer user_data)
{
	return start_add(request, user_data, TRUE);
}

static gboolean
form_ids(
	HtmxRequest  *request,
	const gchar  *prefix,
	guint         most,
	GArray      **out
);

/* The most album ids a list field (offered=, albums=) carries: more than an
 * artist's list or a follow's albums hold. */
#define MAX_LISTED 5000

/* The ids of a field "1,2,3" (empty: none); FALSE when there are too many
 * or one is not a number. */
static gboolean
listed_ids(
	const gchar  *text,
	GArray      **out
){
	g_auto(GStrv) parts = NULL;
	guint i;

	*out = g_array_new(FALSE, FALSE, sizeof(gint64));
	if (text == NULL || text[0] == '\0')
		return TRUE;
	parts = g_strsplit(text, ",", MAX_LISTED + 2);
	for (i = 0; parts[i] != NULL; i++) {
		gint64 id = number_of(parts[i]);

		if (id <= 0 || i >= MAX_LISTED)
			return FALSE;
		g_array_append_val(*out, id);
	}
	return TRUE;
}

/* ── An artist's albums by type ─────────────────────────────────── */

static AxisMusicGroup
group_of_title(const AxisMetaTitle *title)
{
	return axis_music_group_of(title->album != NULL ? title->album->primary_type : NULL,
		title->album != NULL ? title->album->secondary_types : NULL);
}

/* The table of one type's albums; add each with albums_row(). */
static HtmxNode *
albums_table(void)
{
	static const AxisWebColumn columns[] = {
		{ "Album", AXIS_WEB_COL_NAME },
		{ "Year", AXIS_WEB_COL_COUNT },
		{ "State", AXIS_WEB_COL_STATE },
		{ NULL, 0 }
	};
	HtmxNode *table = axis_web_table_new("artist-albums", columns);

	htmx_element_add_class(HTMX_ELEMENT(table), "pick-table");
	return table;
}

/*
 * A row of it.  An album that Axis manages has its state and the way to its
 * page, and no box, so that it cannot be added twice.  Any other has, with
 * @prefix (nullable: a page that adds nothing), the box "album-<id>", and
 * @note (nullable) in the place of a state.
 */
static HtmxNode *
albums_row(
	const AxisMetaTitle  *title,
	const AxisAlbumFacts *managed,
	const gchar          *prefix,
	gboolean              ticked,
	const gchar          *note
){
	HtmxTr *row = htmx_tr_new();
	HtmxTd *cell = htmx_td_new();
	HtmxTd *state = htmx_td_new();
	HtmxBdi *name = htmx_bdi_new();
	g_autofree gchar *year = title->year > 0 ? g_strdup_printf("%d", title->year) : g_strdup("");

	htmx_node_set_text_content(HTMX_NODE(name), title->title);
	if (managed != NULL) {
		const AxisAlbumState now = axis_album_derive(managed, NULL);
		g_autofree gchar *href = album_href(managed->id);
		HtmxA *link = htmx_a_new_with_href(href);

		if (prefix != NULL)
			htmx_element_add_class(HTMX_ELEMENT(cell), "pick-none");
		ADD(link, name);
		ADD(cell, link);
		ADD(state, now == AXIS_ALBUM_IN_LIBRARY ? axis_web_browser_badge("In your library", "badge-succeeded") :
			state_badge(now));
	} else if (prefix != NULL) {
		g_autofree gchar *id = g_strdup_printf("%s-%" G_GINT64_FORMAT, prefix, title->id);
		g_autofree gchar *field = g_strdup_printf("album-%" G_GINT64_FORMAT, title->id);
		HtmxInput *box = htmx_input_new(HTMX_INPUT_CHECKBOX);
		HtmxLabel *label = htmx_label_new_for(id);

		htmx_element_set_id(HTMX_ELEMENT(box), id);
		htmx_input_set_name(box, field);
		htmx_input_set_value(box, "yes");
		if (ticked)
			htmx_element_set_attribute(HTMX_ELEMENT(box), "checked", "checked");
		ADD(cell, box);
		ADD(label, name);
		ADD(cell, label);
		if (note != NULL)
			ADD(state, text_node(HTMX_NODE(htmx_span_new()), "help", note));
	} else {
		ADD(cell, name);
	}
	if (title->album != NULL && title->album->disambiguation != NULL) {
		g_autofree gchar *text = g_strdup_printf(" (%s)", title->album->disambiguation);

		ADD(cell, text_node(HTMX_NODE(htmx_span_new()), "help", text));
	}
	ADD(row, cell);
	ADD(row, htmx_td_new_with_text(year));
	ADD(row, state);
	return HTMX_NODE(row);
}

/* A type's heading with how many albums it holds: "Singles 12". */
static HtmxNode *
albums_heading(
	AxisMusicGroup group,
	guint          n
){
	HtmxHeading *title = htmx_h2_new();
	g_autofree gchar *count = g_strdup_printf("%u", n);

	ADD(title, text_node(HTMX_NODE(htmx_span_new()), NULL, axis_music_group_label(group)));
	ADD(title, text_node(HTMX_NODE(htmx_span_new()), "tab-count", count));
	return HTMX_NODE(title);
}

/* ── Following an artist (stage 5) ──────────────────────────────── */

/*
 * GET  /music/artists/:id/follow          the form: the two modes, the types,
 *                                         the profile and the folder
 * POST /music/artists/:id/follow          mode=new|all, type-<n>=yes,
 *                                         profile=, root=; "all" answers the
 *                                         review of the artist's albums
 *                                         first, and follows when it is sent
 *                                         back with reviewed=yes
 *                                         (album-<id>=yes for the albums
 *                                         ticked, offered=<id>,... for every
 *                                         album the list offered: those left
 *                                         unticked are refused)
 * GET  /music/artists/:id/stop            what Stop following does
 * GET  /music/artists/:id/stop-and-remove what the second way does, with
 *                                         the albums it removes
 * POST /music/artists/:id/stop            confirm=yes, remove=yes|no,
 *                                         albums=<id>,... (the albums the
 *                                         second way's page listed)
 *
 * None of them asks MusicBrainz: the review reads the albums stored, and
 * the follow is read by the refresh job (axis_music_run_refresh_follows()).
 * All are administrators'.
 */

typedef enum
{
	FOLLOW_FORM,
	FOLLOW_REVIEW,
	FOLLOW_START,
	FOLLOW_STOP_PAGE,
	FOLLOW_STOP
} FollowStep;

typedef struct
{
	FollowStep            step;
	gint64                id;		/* meta_music_artist */
	gboolean              all;
	guint                 types;
	gint64                profile_id;
	gint64                root_id;
	gboolean              root_given;
	gboolean              remove;
	GArray               *listed;	/* the albums the confirmation listed */
	GArray               *picks;
	GArray               *offered;	/* the albums the reviewed list offered */
	gchar                *user;
	AxisMetaMusicArtist  *artist;
	GPtrArray            *titles;
	GHashTable           *albums;
	GHashTable           *refused;	/* title id -> "removed", "unticked" */
	GPtrArray            *profiles;
	GPtrArray            *folders;
	AxisMusicFollow      *follow;
	AxisMusicFollowPlan  *plan;
	guint                 added;
	guint                 removed;
	GPtrArray            *kept;	/* AxisMusicFollowAlbum: listed, not removed */
	GError               *error;
} FollowWork;

static void
follow_work_free(gpointer data)
{
	FollowWork *work = data;

	g_clear_pointer(&work->picks, g_array_unref);
	g_clear_pointer(&work->offered, g_array_unref);
	g_clear_pointer(&work->listed, g_array_unref);
	g_clear_pointer(&work->kept, g_ptr_array_unref);
	g_clear_pointer(&work->refused, g_hash_table_unref);
	g_free(work->user);
	g_clear_pointer(&work->artist, axis_meta_music_artist_free);
	g_clear_pointer(&work->titles, g_ptr_array_unref);
	g_clear_pointer(&work->albums, g_hash_table_unref);
	g_clear_pointer(&work->profiles, g_ptr_array_unref);
	g_clear_pointer(&work->folders, g_ptr_array_unref);
	g_clear_pointer(&work->follow, axis_music_follow_free);
	g_clear_pointer(&work->plan, axis_music_follow_plan_free);
	g_clear_error(&work->error);
	g_free(work);
}

static void
follow_run(
	AxisMusic *self,
	gpointer   data
){
	FollowWork *work = data;
	g_autoptr(GArray) ids = g_array_new(FALSE, FALSE, sizeof(gint64));
	guint i;

	if (work->step == FOLLOW_START) {
		AxisMusicFollowSpec spec;

		/* No folder chosen: the only one, when there is exactly one. */
		if (!work->root_given) {
			g_autoptr(GPtrArray) folders = NULL;

			if (!axis_music_folders(self, &folders, &work->error))
				return;
			if (folders->len == 1)
				work->root_id = ((const AxisMusicFolder *)g_ptr_array_index(folders, 0))->id;
		}
		memset(&spec, 0, sizeof(spec));
		spec.artist_id = work->id;
		spec.all = work->all;
		spec.types = work->types;
		spec.profile_id = work->profile_id;
		spec.root_id = work->root_id;
		spec.picks = work->picks;
		spec.offered = work->offered;
		(void)axis_music_follow_start(self, &spec, work->user, NULL, &work->added, &work->error);
		return;
	}
	if (work->step == FOLLOW_STOP) {
		(void)axis_music_follow_stop(self, work->id, work->remove, work->listed, work->user, &work->removed,
			&work->kept, &work->error);
		return;
	}
	if (!axis_meta_music_load_artist(self->meta, work->id, NULL, &work->artist, &work->error) ||
	    work->artist == NULL)
		return;
	if (work->step == FOLLOW_STOP_PAGE) {
		(void)axis_music_follow_plan(self, work->id, &work->plan, &work->error);
		return;
	}
	if (!axis_music_follow_get(self, work->id, &work->follow, &work->error))
		return;
	if (work->step == FOLLOW_FORM) {
		if (!axis_music_profiles(self, &work->profiles, &work->error))
			return;
		(void)axis_music_folders(self, &work->folders, &work->error);
		return;
	}
	/* The review: the albums stored, as the artist's page lists them, and
	 * those a person said no to before. */
	if (!axis_meta_music_load_artist_albums(self->meta, work->id, &work->titles, &work->error))
		return;
	for (i = 0; i < work->titles->len; i++)
		g_array_append_val(ids, ((const AxisMetaTitle *)g_ptr_array_index(work->titles, i))->id);
	if (!axis_music_find_titles(self, ids, &work->albums, &work->error))
		return;
	(void)axis_music_follow_refused(self, work->id, work->titles, &work->refused, &work->error);
}

/* An error of a follow, as a page that links back to the artist. */
static HtmxResponse *
follow_error(
	HtmxRequest *request,
	FollowWork  *work,
	const gchar *heading_text
){
	g_autofree gchar *message = NULL;
	g_autofree gchar *back = artist_href(work->id);
	guint status;

	if (work->error->domain != AXIS_MUSIC_ERROR)
		return axis_web_internal_error(request, work->error);
	message = g_strdup_printf("%c%s%s", g_ascii_toupper(work->error->message[0]), work->error->message + 1,
		g_str_has_suffix(work->error->message, ".") ? "" : ".");
	status = work->error->code == AXIS_MUSIC_ERROR_NOT_FOUND ? 404 :
		work->error->code == AXIS_MUSIC_ERROR_INVALID ? 400 : 409;
	return axis_web_error_respond_link(request, status, heading_text, message, back, "Open the artist's page");
}

static HtmxNode *
mode_radio(
	const gchar *value,
	const gchar *id,
	const gchar *label_text,
	const gchar *help,
	gboolean     checked
){
	HtmxDiv *div = htmx_div_new();
	HtmxInput *input = htmx_input_new(HTMX_INPUT_RADIO);
	HtmxLabel *label = htmx_label_new_for(id);
	HtmxP *words = htmx_p_new();

	htmx_element_add_class(HTMX_ELEMENT(div), "kind-option");
	htmx_input_set_name(input, "mode");
	htmx_input_set_value(input, value);
	htmx_element_set_id(HTMX_ELEMENT(input), id);
	if (checked)
		htmx_element_set_attribute(HTMX_ELEMENT(input), "checked", "checked");
	htmx_node_set_text_content(HTMX_NODE(label), label_text);
	htmx_element_add_class(HTMX_ELEMENT(words), "help");
	htmx_node_set_text_content(HTMX_NODE(words), help);
	ADD(div, input);
	ADD(div, label);
	ADD(div, words);
	return HTMX_NODE(div);
}

/* The checkboxes of the album types, @types ticked. */
static HtmxNode *
type_boxes(guint types)
{
	HtmxDiv *box = htmx_div_new();
	guint g;

	ADD(box, heading(2, "Album types to take"));
	ADD(box, axis_web_storage_text("help", "The studio albums and the EPs are ticked. A single, a live album, a "
		"compilation or another kind is left out unless you tick it."));
	for (g = 0; g < AXIS_MUSIC_N_GROUPS; g++) {
		g_autofree gchar *id = g_strdup_printf("follow-type-%u", g);
		g_autofree gchar *name = g_strdup_printf("type-%u", g);

		ADD(box, axis_web_storage_checkbox_full(id, axis_music_group_label((AxisMusicGroup)g), name, FALSE,
			(types & (1u << g)) != 0));
	}
	return HTMX_NODE(box);
}

static HtmxResponse *
follow_form_page(
	HtmxRequest *request,
	FollowWork  *work
){
	g_autoptr(HtmxDiv) content = htmx_div_new();
	g_autofree gchar *action = g_strdup_printf("/music/artists/%" G_GINT64_FORMAT "/follow", work->id);
	g_autofree gchar *title = g_strdup_printf("Follow %s", work->artist->name);
	g_autofree gchar *back = artist_href(work->id);
	HtmxForm *form;
	HtmxDiv *choices;

	if (work->follow != NULL) {
		g_clear_error(&work->error);
		g_set_error_literal(&work->error, AXIS_MUSIC_ERROR, AXIS_MUSIC_ERROR_EXISTS,
			"Axis follows that artist already");
		return follow_error(request, work, "Not followed");
	}
	{
		HtmxHeading *h1 = htmx_h1_new();
		HtmxBdi *name = htmx_bdi_new();

		htmx_node_set_text_content(HTMX_NODE(name), title);
		ADD(h1, name);
		ADD(content, h1);
	}
	ADD(content, axis_web_page_intro("Axis reads the artist's albums at MusicBrainz once a day, in the background, "
		"and adds each album of the types you choose that MusicBrainz lists with a first release after today (the "
		"date in UTC). An album you remove from Axis is never added again by a follow. Nothing is asked of "
		"MusicBrainz while you fill this in."));
	form = post_form(request, action);
	htmx_element_set_id(HTMX_ELEMENT(form), "follow-form");
	ADD(form, mode_radio("new", "follow-mode-new", "Only new albums", "Axis adds nothing now. It adds each album "
		"of the chosen types that MusicBrainz lists with a first release after today.", TRUE));
	ADD(form, mode_radio("all", "follow-mode-all", "All albums, from a list I review", "Axis lists the artist's "
		"albums next, with the chosen types ticked, and adds the ones you leave ticked. After that it adds only "
		"new albums.", FALSE));
	ADD(form, type_boxes(axis_music_follow_default_types()));
	choices = htmx_div_new();
	htmx_element_add_class(HTMX_ELEMENT(choices), "inline-form");
	ADD(choices, profile_field(work->profiles, 0, "follow-profile"));
	ADD(choices, folder_field(work->folders, -1, "follow-root"));
	ADD(choices, submit_button("Follow", "button-primary"));
	ADD(form, choices);
	ADD(content, form);
	{
		HtmxP *line = htmx_p_new();

		ADD(line, axis_web_browser_link(back, "Go back to the artist"));
		ADD(content, line);
	}
	return axis_web_page_respond(request, title, HTMX_NODE(content));
}

/* "All albums": the list to review. Nothing is added until it is sent
 * back. */
static HtmxResponse *
follow_review_page(
	HtmxRequest *request,
	FollowWork  *work
){
	g_autoptr(HtmxDiv) content = htmx_div_new();
	g_autofree gchar *action = g_strdup_printf("/music/artists/%" G_GINT64_FORMAT "/follow", work->id);
	g_autofree gchar *title = g_strdup_printf("Follow %s: review its albums", work->artist->name);
	g_autofree gchar *back = artist_href(work->id);
	g_autofree gchar *profile = g_strdup_printf("%" G_GINT64_FORMAT, work->profile_id);
	g_autofree gchar *root = g_strdup_printf("%" G_GINT64_FORMAT, work->root_id);
	g_autoptr(GString) offered_ids = g_string_new(NULL);
	HtmxForm *form;
	guint offered = 0;
	guint g;
	guint i;

	if (work->follow != NULL) {
		g_clear_error(&work->error);
		g_set_error_literal(&work->error, AXIS_MUSIC_ERROR, AXIS_MUSIC_ERROR_EXISTS,
			"Axis follows that artist already");
		return follow_error(request, work, "Not followed");
	}
	ADD(content, heading(1, title));
	ADD(content, axis_web_page_intro("These are the artist's albums as Axis has them stored. The ones of the types "
		"you chose are ticked, except those you said no to before. Axis adds the ones you leave ticked now, and "
		"after that only albums that come out later. An album you leave unticked is never added by a follow, "
		"whatever its date."));
	form = post_form(request, action);
	htmx_element_add_class(HTMX_ELEMENT(form), "pick-form");
	htmx_element_set_id(HTMX_ELEMENT(form), "follow-review");
	ADD(form, hidden("mode", "all"));
	ADD(form, hidden("reviewed", "yes"));
	ADD(form, hidden("profile", profile));
	ADD(form, hidden("root", work->root_given ? root : "0"));
	for (g = 0; g < AXIS_MUSIC_N_GROUPS; g++) {
		g_autofree gchar *name = g_strdup_printf("type-%u", g);

		if ((work->types & (1u << g)) != 0)
			ADD(form, hidden(name, "yes"));
	}
	for (g = 0; g < AXIS_MUSIC_N_GROUPS; g++) {
		HtmxTbody *body = NULL;
		guint n = 0;

		for (i = 0; i < work->titles->len; i++) {
			const AxisMetaTitle *title_row = g_ptr_array_index(work->titles, i);
			const AxisAlbumFacts *managed = work->albums != NULL ?
				g_hash_table_lookup(work->albums, &title_row->id) : NULL;
			const gchar *how = managed == NULL && work->refused != NULL ? g_hash_table_lookup(work->refused,
				&title_row->id) : NULL;

			if (group_of_title(title_row) != g)
				continue;
			if (body == NULL)
				body = htmx_tbody_new();
			n++;
			ADD(body, albums_row(title_row, managed, "follow-album", (work->types & (1u << g)) != 0 && how == NULL,
				how == NULL ? NULL : g_strcmp0(how, "removed") == 0 ? "You removed it from Axis before" :
				"You left it unticked before"));
			if (managed != NULL)
				continue;
			if (offered_ids->len > 0)
				g_string_append_c(offered_ids, ',');
			g_string_append_printf(offered_ids, "%" G_GINT64_FORMAT, title_row->id);
			offered++;
		}
		if (body != NULL) {
			HtmxSection *part = htmx_section_new();
			HtmxNode *table = albums_table();

			htmx_element_add_class(HTMX_ELEMENT(part), "title-group");
			ADD(part, albums_heading(g, n));
			ADD(table, body);
			ADD(part, table);
			ADD(form, part);
		}
	}
	if (work->titles->len == 0)
		ADD(form, axis_web_storage_text("help", "Axis has no album of this artist stored. Open the artist's page "
			"first, which reads its list from MusicBrainz, or follow for new albums only."));
	else if (offered == 0)
		ADD(form, axis_web_storage_text("help", "Every album listed is in Music already."));
	/* What the list offered: the albums left unticked are refused. */
	ADD(form, hidden("offered", offered_ids->str));
	ADD(form, submit_button("Follow and add these albums", "button-primary"));
	ADD(content, form);
	{
		HtmxP *line = htmx_p_new();

		ADD(line, axis_web_browser_link(back, "Go back to the artist without following"));
		ADD(content, line);
	}
	return axis_web_page_respond(request, title, HTMX_NODE(content));
}

/* "Stop following": what it does, and what it does not. */
static HtmxResponse *
stop_page(
	HtmxRequest *request,
	FollowWork  *work
){
	g_autoptr(HtmxDiv) content = htmx_div_new();
	g_autofree gchar *action = g_strdup_printf("/music/artists/%" G_GINT64_FORMAT "/stop", work->id);
	g_autofree gchar *back = artist_href(work->id);
	g_autofree gchar *title = NULL;
	g_autofree gchar *outcome = NULL;
	g_autoptr(GString) listed = g_string_new(NULL);
	HtmxForm *form;
	const AxisMusicFollowPlan *plan = work->plan;
	gboolean remove = work->remove;
	guint kept;

	if (plan == NULL) {
		g_clear_error(&work->error);
		g_set_error_literal(&work->error, AXIS_MUSIC_ERROR, AXIS_MUSIC_ERROR_NOT_FOUND,
			"Axis does not follow that artist");
		return follow_error(request, work, "Not followed");
	}
	title = remove ? g_strdup_printf("Stop following %s and remove its albums without files?", work->artist->name) :
		g_strdup_printf("Stop following %s?", work->artist->name);
	kept = plan->with_files + plan->downloading;
	ADD(content, heading(1, title));
	if (!remove) {
		outcome = g_strdup_printf("Axis stops looking for new albums of %s. The %u albums the follow added stay in "
			"Music, with their files and downloads: nothing is removed, and no file is touched. You can follow the "
			"artist again later.", work->artist->name, plan->follow->albums);
	} else if (plan->removable->len == 0) {
		outcome = g_strdup_printf("Axis stops looking for new albums of %s. The follow added no album that has no "
			"file and no download under way, so no album is removed. No file is touched.", work->artist->name);
	} else {
		outcome = g_strdup_printf("Axis stops looking for new albums of %s, and removes the %u albums that the "
			"follow added and that have no file. Their details stay known, and their history keeps their names. "
			"No follow adds them again.%s%s", work->artist->name, plan->removable->len, plan->originals == NULL ?
			" No file is touched." : "", kept > 0 ? " The other albums the follow added stay." : "");
	}
	ADD(content, axis_web_storage_text(NULL, outcome));
	if (remove && plan->originals != NULL)
		ADD(content, axis_web_storage_text("notice", plan->originals));
	if (remove && plan->removable->len > 0) {
		HtmxUl *list = htmx_ul_new();
		guint i;

		htmx_element_set_id(HTMX_ELEMENT(list), "stop-removes");
		for (i = 0; i < plan->removable->len; i++) {
			const AxisMusicFollowAlbum *album = g_ptr_array_index(plan->removable, i);
			HtmxLi *item = htmx_li_new();
			HtmxBdi *name = htmx_bdi_new();

			htmx_node_set_text_content(HTMX_NODE(name), album->label);
			ADD(item, name);
			ADD(list, item);
			g_string_append_printf(listed, "%s%" G_GINT64_FORMAT, i > 0 ? "," : "", album->album_id);
		}
		ADD(content, list);
		ADD(content, axis_web_storage_text("help", "Axis removes these albums and no other. One that gets a file or "
			"a download before you confirm stays, and the next page says so."));
	}
	if (remove && kept > 0) {
		g_autofree gchar *stay = g_strdup_printf("%u albums stay because they have files (%u) or a download that "
			"was sent or waits to be imported (%u).", kept, plan->with_files, plan->downloading);

		ADD(content, axis_web_storage_text("help", stay));
	}
	form = post_form(request, action);
	ADD(form, hidden("confirm", "yes"));
	ADD(form, hidden("remove", remove ? "yes" : "no"));
	if (remove)
		ADD(form, hidden("albums", listed->str));
	ADD(form, submit_button(remove ? "Stop following and remove albums" : "Stop following",
		remove ? "button-danger" : "button-primary"));
	ADD(content, form);
	{
		HtmxP *line = htmx_p_new();

		ADD(line, axis_web_browser_link(back, "Keep following, and go back to the artist"));
		ADD(content, line);
	}
	return axis_web_page_respond(request, title, HTMX_NODE(content));
}

/* What Stop following and remove did when some albums it listed were not
 * removed: those, and why each stays. */
static HtmxResponse *
stopped_page(
	HtmxRequest *request,
	FollowWork  *work
){
	g_autoptr(HtmxDiv) content = htmx_div_new();
	g_autofree gchar *back = artist_href(work->id);
	g_autofree gchar *said = g_strdup_printf("Axis no longer follows this artist. It removed %u of the albums the "
		"confirmation listed. The %u below were not removed, and stay in Music. No file was touched.", work->removed,
		work->kept->len);
	HtmxUl *list = htmx_ul_new();
	HtmxP *line = htmx_p_new();
	guint i;

	ADD(content, heading(1, "No longer followed"));
	ADD(content, axis_web_storage_text(NULL, said));
	htmx_element_set_id(HTMX_ELEMENT(list), "stop-kept");
	for (i = 0; i < work->kept->len; i++) {
		const AxisMusicFollowAlbum *album = g_ptr_array_index(work->kept, i);
		g_autofree gchar *why = g_strdup_printf(": %s.", album->why);
		HtmxLi *item = htmx_li_new();
		HtmxBdi *name = htmx_bdi_new();

		htmx_node_set_text_content(HTMX_NODE(name), album->label);
		ADD(item, name);
		ADD(item, text_node(HTMX_NODE(htmx_span_new()), NULL, why));
		ADD(list, item);
	}
	ADD(content, list);
	ADD(line, axis_web_browser_link(back, "Open the artist's page"));
	ADD(content, line);
	return axis_web_page_respond(request, "No longer followed", HTMX_NODE(content));
}

static HtmxResponse *
follow_done(
	AxisMusic   *self,
	HtmxRequest *request,
	gpointer     data
){
	FollowWork *work = data;
	g_autofree gchar *location = NULL;

	(void)self;
	if (work->error != NULL)
		return follow_error(request, work, work->step == FOLLOW_STOP || work->step == FOLLOW_STOP_PAGE ?
			"Not stopped" : "Not followed");
	if (work->artist == NULL && work->step != FOLLOW_START && work->step != FOLLOW_STOP)
		return axis_web_error_respond(request, 404, "Not found", "There is no such artist.");
	switch (work->step) {
	case FOLLOW_FORM:
		return follow_form_page(request, work);
	case FOLLOW_REVIEW:
		return follow_review_page(request, work);
	case FOLLOW_STOP_PAGE:
		return stop_page(request, work);
	case FOLLOW_START:
		axis_web_storage_audit(request, "artist %" G_GINT64_FORMAT " followed, %u albums added", work->id,
			work->added);
		location = artist_href(work->id);
		return axis_web_place_redirect(request, location, "followed", NULL);
	default:
		axis_web_storage_audit(request, "artist %" G_GINT64_FORMAT " no longer followed, %u albums removed, %u listed "
			"kept", work->id, work->removed, work->kept != NULL ? work->kept->len : 0);
		if (work->kept != NULL && work->kept->len > 0)
			return stopped_page(request, work);
		location = artist_href(work->id);
		return axis_web_place_redirect(request, location, work->remove ? "unfollowed-removed" : "unfollowed", NULL);
	}
}

/* The types the form ticked, as a bit set; 0 when it ticked none. */
static guint
form_types(HtmxRequest *request)
{
	guint types = 0;
	guint g;

	for (g = 0; g < AXIS_MUSIC_N_GROUPS; g++) {
		g_autofree gchar *name = g_strdup_printf("type-%u", g);

		if (axis_web_storage_form_yes(request, name))
			types |= 1u << g;
	}
	return types;
}

static HtmxResponse *
start_follow(
	HtmxRequest *request,
	GHashTable  *params,
	gpointer     user_data,
	FollowStep   step
){
	FollowWork *work = g_new0(FollowWork, 1);
	const gchar *root = htmx_request_get_form_value(request, "root");
	const gchar *mode = htmx_request_get_form_value(request, "mode");
	const gchar *albums = htmx_request_get_form_value(request, "albums");

	work->step = step;
	work->id = param_id(params);
	work->user = g_strdup(axis_web_request_get_username(request));
	if (work->id <= 0) {
		follow_work_free(work);
		return axis_web_error_respond(request, 404, "Not found", "There is nothing at this address.");
	}
	if (step == FOLLOW_START) {
		work->all = g_strcmp0(mode, "all") == 0;
		work->types = form_types(request);
		work->profile_id = number_of(htmx_request_get_form_value(request, "profile"));
		work->root_given = root != NULL;
		work->root_id = number_of(root);
		if (!work->all && g_strcmp0(mode, "new") != 0) {
			follow_work_free(work);
			return axis_web_error_respond(request, 400, "Not followed", "Choose whether to follow all albums or only "
				"new ones.");
		}
		if (work->types == 0) {
			follow_work_free(work);
			return axis_web_error_respond(request, 400, "Not followed", "Tick at least one album type to take.");
		}
		/* "All albums" shows the list first; the list sent back follows. */
		if (work->all && !axis_web_storage_form_yes(request, "reviewed"))
			work->step = FOLLOW_REVIEW;
		else if (work->all && (!form_ids(request, "album-", MAX_PICKS, &work->picks) ||
		    !listed_ids(htmx_request_get_form_value(request, "offered"), &work->offered))) {
			follow_work_free(work);
			return axis_web_error_respond(request, 400, "Not followed", "Too many albums were listed or ticked.");
		}
	}
	if (step == FOLLOW_STOP) {
		work->remove = g_strcmp0(htmx_request_get_form_value(request, "remove"), "yes") == 0;
		if (!axis_web_storage_form_yes(request, "confirm")) {
			follow_work_free(work);
			return axis_web_error_respond(request, 400, "Not stopped", "Stopping a follow is confirmed on the page "
				"that says what it does.");
		}
		/* The albums the page listed, and no other, are removed. */
		if (work->remove && (albums == NULL || !listed_ids(albums, &work->listed))) {
			follow_work_free(work);
			return axis_web_error_respond(request, 400, "Not stopped", "Removing the albums is confirmed on the "
				"page that lists them.");
		}
	}
	return axis_music_web_dispatch(user_data, request, follow_run, follow_done, work, follow_work_free);
}

static HtmxResponse *
handle_follow_form(HtmxRequest *request, GHashTable *params, gpointer user_data)
{
	return start_follow(request, params, user_data, FOLLOW_FORM);
}

static HtmxResponse *
handle_follow(HtmxRequest *request, GHashTable *params, gpointer user_data)
{
	return start_follow(request, params, user_data, FOLLOW_START);
}

static HtmxResponse *
handle_stop_page(HtmxRequest *request, GHashTable *params, gpointer user_data)
{
	return start_follow(request, params, user_data, FOLLOW_STOP_PAGE);
}

static HtmxResponse *
handle_stop_remove_page(HtmxRequest *request, GHashTable *params, gpointer user_data)
{
	FollowWork *work;
	gint64 id = param_id(params);

	if (id <= 0)
		return axis_web_error_respond(request, 404, "Not found", "There is nothing at this address.");
	work = g_new0(FollowWork, 1);
	work->step = FOLLOW_STOP_PAGE;
	work->id = id;
	work->remove = TRUE;
	return axis_music_web_dispatch(user_data, request, follow_run, follow_done, work, follow_work_free);
}

static HtmxResponse *
handle_stop(HtmxRequest *request, GHashTable *params, gpointer user_data)
{
	return start_follow(request, params, user_data, FOLLOW_STOP);
}

/* The card of an artist's page: Follow, or what the follow is and how it
 * stops. */
static HtmxNode *
follow_card(
	HtmxRequest        *request,
	gint64              id,
	const AxisMusicFollow *follow
){
	HtmxNode *card = card_new(follow != NULL ? "Followed" : "Follow this artist");
	g_autoptr(AxisWebActionRow) row = axis_web_action_row_new(request);
	g_autofree gchar *form = g_strdup_printf("/music/artists/%" G_GINT64_FORMAT "/follow", id);
	g_autofree gchar *stop = g_strdup_printf("/music/artists/%" G_GINT64_FORMAT "/stop", id);
	g_autofree gchar *stop_remove = g_strdup_printf("/music/artists/%" G_GINT64_FORMAT "/stop-and-remove", id);

	htmx_element_set_id(HTMX_ELEMENT(card), "follow");
	if (follow == NULL) {
		ADD(card, axis_web_storage_text(NULL, "Axis can look for this artist's new albums once a day, in the "
			"background, and add each one of the types you choose, or start with a list of all its albums that you "
			"review. Nothing is followed until you choose it."));
		axis_web_action_row_link(row, AXIS_WEB_ACTION_MAIN, form, "Follow");
		ADD(card, axis_web_action_row_end(g_steal_pointer(&row)));
		return card;
	}
	{
		g_autofree gchar *types = axis_music_follow_types_text(follow->types);
		g_autofree gchar *said = g_strdup_printf("Axis follows %s since %s (%s). Each day it adds the albums of these "
			"types that MusicBrainz lists with a first release after that day, a date in UTC: %s. It adds them with the format "
			"profile %s. It has added %u albums so far.", follow->artist_name, follow->since, follow->all ?
			"started from a list that you reviewed" : "new albums only", types, follow->profile_name, follow->albums);

		ADD(card, axis_web_storage_text(NULL, said));
	}
	if (follow->read_us > 0) {
		g_autofree gchar *when = axis_web_storage_format_time(follow->read_us, "");
		g_autofree gchar *said = g_strdup_printf("Its albums were last read from MusicBrainz at %s.", when);

		ADD(card, axis_web_storage_text("help", said));
	} else {
		ADD(card, axis_web_storage_text("help", "Its albums have not been read from MusicBrainz yet: the next run "
			"of the daily job reads them."));
	}
	if (follow->failures > 0) {
		g_autofree gchar *said = g_strdup_printf("The last %u reads of its albums failed: %s", follow->failures,
			follow->failed_why != NULL ? follow->failed_why : "MusicBrainz did not answer.");

		ADD(card, axis_web_storage_text("notice notice-warning", said));
	}
	axis_web_action_row_link(row, AXIS_WEB_ACTION_PLAIN, stop, "Stop following");
	axis_web_action_row_link(row, AXIS_WEB_ACTION_DANGER, stop_remove, "Stop following and remove its albums without files");
	ADD(card, axis_web_action_row_end(g_steal_pointer(&row)));
	return card;
}


/* ── An artist's page ───────────────────────────────────────────── */

typedef struct
{
	gint64               id;	/* meta_music_artist */
	gboolean             admin;
	AxisMetaMusicArtist *artist;
	GPtrArray           *titles;	/* AxisMetaTitle, its albums as stored */
	GHashTable          *albums;	/* title id -> AxisAlbumFacts, managed */
	GPtrArray           *profiles;
	GPtrArray           *folders;
	gchar               *problem;	/* MusicBrainz did not answer */
	gboolean             can_retry;	/* ... when its list was asked for: Try again */
	gint64               retry_us;	/* when a visit asks again */
	gboolean             asking;	/* MusicBrainz is still being asked for its list */
	gboolean             whole;
	AxisMusicFollow     *follow;	/* an administrator's page: the follow of it, if any */
	gboolean             songs;	/* the same: an album that credits the artist has a song on disk */
	/* Tick all and Untick all: the form as it was, sent back. */
	GHashTable          *ticks;	/* title id (gint64 *): ticked; NULL: as each type starts */
	guint                tick_group;	/* the type whose button was pressed */
	gboolean             tick_all;	/* ... and which of the two */
	gint64               profile_id;
	gint64               root_id;	/* -1: not chosen */
	GError              *error;
} ArtistWork;

static void
artist_work_free(gpointer data)
{
	ArtistWork *work = data;

	g_clear_pointer(&work->artist, axis_meta_music_artist_free);
	g_clear_pointer(&work->titles, g_ptr_array_unref);
	g_clear_pointer(&work->albums, g_hash_table_unref);
	g_clear_pointer(&work->profiles, g_ptr_array_unref);
	g_clear_pointer(&work->folders, g_ptr_array_unref);
	g_clear_pointer(&work->follow, axis_music_follow_free);
	g_clear_pointer(&work->ticks, g_hash_table_unref);
	g_free(work->problem);
	g_clear_error(&work->error);
	g_free(work);
}

static void
artist_run(
	AxisMusic *self,
	gpointer   data
){
	ArtistWork *work = data;
	g_autoptr(GArray) ids = g_array_new(FALSE, FALSE, sizeof(gint64));
	guint i;

	if (!axis_meta_music_load_artist(self->meta, work->id, NULL, &work->artist, &work->error) ||
	    work->artist == NULL)
		return;
	/* Its list from MusicBrainz, for an administrator, when it was never
	 * read and did not fail to be of late; a person who is not one sees
	 * what is stored. */
	if (work->admin && work->artist->groups_fetched_us == 0) {
		g_autoptr(AxisMusicLookup) lookup = NULL;
		gboolean done = FALSE;

		if (axis_music_recent_failure(self, AXIS_MUSIC_FAILED_ARTIST, work->id, NULL, &work->retry_us,
		        &work->problem)) {
			work->can_retry = TRUE;
			goto stored;
		}
		lookup = axis_music_lookup_artist(self, work->id, &done);
		if (!done) {
			work->asking = TRUE;
			goto stored;
		}
		if (lookup->problem != NULL) {
			work->problem = g_strdup(lookup->problem);
			work->can_retry = axis_music_recent_failure(self, AXIS_MUSIC_FAILED_ARTIST, work->id, NULL,
				&work->retry_us, NULL);
			goto stored;
		}
		g_clear_pointer(&work->artist, axis_meta_music_artist_free);
		if (!axis_meta_music_load_artist(self->meta, work->id, NULL, &work->artist, &work->error) ||
		    work->artist == NULL)
			return;
	}
stored:
	work->whole = work->artist->groups_whole;
	if (!axis_meta_music_load_artist_albums(self->meta, work->id, &work->titles, &work->error))
		return;
	for (i = 0; i < work->titles->len; i++)
		g_array_append_val(ids, ((const AxisMetaTitle *)g_ptr_array_index(work->titles, i))->id);
	if (!axis_music_find_titles(self, ids, &work->albums, &work->error))
		return;
	if (work->admin && (!axis_music_profiles(self, &work->profiles, &work->error) ||
	    !axis_music_folders(self, &work->folders, &work->error) ||
	    !axis_music_follow_get(self, work->id, &work->follow, &work->error)))
		return;
	if (work->admin) {
		g_autoptr(AxisDbResult) row = NULL;
		g_autofree gchar *id = g_strdup_printf("%" G_GINT64_FORMAT, work->id);
		const gchar *params[1] = { id };

		if (axis_db_pool_exec(self->pool, "SELECT 1 FROM meta_music_credit c JOIN music_album a ON a.title_id = c.title_id"
		        " JOIN music_file f ON f.album_id = a.id WHERE c.artist_id = $1::bigint LIMIT 1", 1, params, &row,
		        &work->error))
			work->songs = axis_db_result_get_n_rows(row) > 0;
	}
}

/* The part of an artist's page that htmx asks for every 2 seconds while its
 * list is asked for. */
static HtmxNode *
artist_fetching_block(gint64 id)
{
	HtmxDiv *block = htmx_div_new();
	g_autofree gchar *href = g_strdup_printf("/music/artists/%" G_GINT64_FORMAT "/fetching", id);

	htmx_element_set_id(HTMX_ELEMENT(block), "artist-fetching");
	poll_part(HTMX_ELEMENT(block), href);
	ADD(block, axis_web_storage_text("help", "Still asking MusicBrainz for the artist's albums. They appear here by "
		"themselves when they come; you can also reload the page."));
	return HTMX_NODE(block);
}

/* The button that ticks or unticks a whole type.  It sends the form as it is
 * and gets the page back with that type's boxes changed and every other box
 * as the person left it; with htmx only the type's own part is replaced. */
static HtmxNode *
tick_button(
	gint64      artist_id,
	guint       group,
	gboolean    all
){
	HtmxButton *button = htmx_button_new_submit();
	g_autofree gchar *path = g_strdup_printf("/music/artists/%" G_GINT64_FORMAT "/ticks", artist_id);
	g_autofree gchar *id = g_strdup_printf("artist-type-%u-%s", group, all ? "all" : "none");
	g_autofree gchar *target = g_strdup_printf("#artist-type-%u", group);
	g_autofree gchar *value = g_strdup_printf("%u-%s", group, all ? "all" : "none");
	g_autofree gchar *aria = g_strdup_printf("%s %s", all ? "Tick all" : "Untick all", axis_music_group_plural(group));

	htmx_node_set_text_content(HTMX_NODE(button), all ? "Tick all" : "Untick all");
	htmx_element_set_id(HTMX_ELEMENT(button), id);
	htmx_element_add_class(HTMX_ELEMENT(button), "button-small");
	htmx_element_set_attribute(HTMX_ELEMENT(button), "name", "tick");
	htmx_element_set_attribute(HTMX_ELEMENT(button), "value", value);
	htmx_element_set_attribute(HTMX_ELEMENT(button), "aria-label", aria);
	htmx_element_set_attribute(HTMX_ELEMENT(button), "formaction", path);
	htmx_element_set_attribute(HTMX_ELEMENT(button), "hx-post", path);
	htmx_element_set_attribute(HTMX_ELEMENT(button), "hx-target", target);
	htmx_element_set_attribute(HTMX_ELEMENT(button), "hx-select", target);
	htmx_element_set_attribute(HTMX_ELEMENT(button), "hx-swap", "outerHTML");
	return HTMX_NODE(button);
}

/* One type of the artist's albums: what it holds, what starts ticked, its
 * two buttons and its table; %NULL for a type with none.  *@offered counts
 * the boxes. */
static HtmxNode *
artist_group(
	const ArtistWork *work,
	guint             group,
	guint            *offered
){
	HtmxSection *part;
	HtmxTbody *body = htmx_tbody_new();
	HtmxNode *table;
	g_autofree gchar *id = g_strdup_printf("artist-type-%u", group);
	guint n = 0;
	guint boxes = 0;
	guint i;

	for (i = 0; i < work->titles->len; i++) {
		const AxisMetaTitle *title = g_ptr_array_index(work->titles, i);
		const AxisAlbumFacts *managed = g_hash_table_lookup(work->albums, &title->id);
		gboolean ticked = axis_music_group_ticked(group);

		if (group_of_title(title) != group)
			continue;
		if (work->ticks != NULL)
			ticked = work->tick_group == group ? work->tick_all : g_hash_table_contains(work->ticks, &title->id);
		ADD(body, albums_row(title, managed, work->admin ? "artist-album" : NULL, ticked, NULL));
		n++;
		boxes += managed == NULL && work->admin ? 1 : 0;
	}
	if (n == 0) {
		g_object_unref(body);
		return NULL;
	}
	part = htmx_section_new();
	htmx_element_set_id(HTMX_ELEMENT(part), id);
	htmx_element_add_class(HTMX_ELEMENT(part), "title-group");
	ADD(part, albums_heading(group, n));
	if (work->admin) {
		const gchar *plural = axis_music_group_plural(group);
		g_autofree gchar *text = boxes == 0 ? g_strdup("Every one is in Music already.") :
			axis_music_group_ticked(group) ? g_strdup_printf("%u of %u ticked to start with.", boxes, n) :
			g_strdup_printf("%c%s are not ticked to start with.", g_ascii_toupper(plural[0]), plural + 1);

		HtmxDiv *line = htmx_div_new();

		htmx_element_add_class(HTMX_ELEMENT(line), "actions");
		htmx_element_add_class(HTMX_ELEMENT(line), "pick-line");
		ADD(line, axis_web_storage_text("help", text));
		if (boxes > 0) {
			ADD(line, tick_button(work->id, group, TRUE));
			ADD(line, tick_button(work->id, group, FALSE));
		}
		ADD(part, line);
	}
	table = albums_table();
	ADD(table, body);
	ADD(part, table);
	*offered += boxes;
	return HTMX_NODE(part);
}

static HtmxResponse *
artist_done(
	AxisMusic   *self,
	HtmxRequest *request,
	gpointer     data
){
	ArtistWork *work = data;
	g_autoptr(HtmxDiv) content = htmx_div_new();
	g_autofree gchar *action = NULL;
	HtmxNode *list_parent;
	HtmxForm *form = NULL;
	guint offered = 0;
	guint g;

	if (work->error != NULL)
		return axis_web_internal_error(request, work->error);
	if (work->artist == NULL)
		return axis_web_error_respond(request, 404, "Not found", "There is no such artist.");
	{
		HtmxNode *notice = done_notice(request, NULL);

		if (notice != NULL)
			ADD(content, notice);
	}
	{
		HtmxHeading *h1 = htmx_h1_new();
		HtmxBdi *name = htmx_bdi_new();

		htmx_node_set_text_content(HTMX_NODE(name), work->artist->name);
		ADD(h1, name);
		ADD(content, h1);
	}
	if (work->artist->disambiguation != NULL)
		ADD(content, text_node(HTMX_NODE(htmx_p_new()), "title-subtitle", work->artist->disambiguation));
	ADD(content, axis_web_page_intro(work->admin ? "The artist's albums as MusicBrainz lists them, by type. The "
		"studio albums and the EPs are ticked; tick or untick any, then add them. Axis adds no later album of the "
		"artist by itself unless you follow the artist." : "The artist's albums as MusicBrainz lists them, by type."));
	if (work->admin)
		ADD(content, follow_card(request, work->id, work->follow));
	if (work->songs) {
		HtmxNode *card = card_new("Tags");
		g_autoptr(AxisWebActionRow) row = axis_web_action_row_new(request);
		g_autofree gchar *href = g_strdup_printf("/music/tags/compare?artist=%" G_GINT64_FORMAT, work->id);

		htmx_element_set_id(HTMX_ELEMENT(card), "tags");
		ADD(card, axis_web_storage_text(NULL, "Axis can compare the tags of this artist's songs in your library with "
			"what MusicBrainz says. It only reads the files."));
		axis_web_action_row_link(row, AXIS_WEB_ACTION_PLAIN, href, "Compare these albums' tags");
		ADD(card, axis_web_action_row_end(g_steal_pointer(&row)));
		ADD(content, card);
		if (work->admin)
			ADD(content, axis_music_web_move_card(request, AXIS_MUSIC_MOVE_SCOPE_ARTIST, work->id));
	}
	if (work->problem != NULL)
		ADD(content, axis_web_storage_text("notice notice-warning", work->problem));
	if (work->can_retry) {
		g_autofree gchar *when = axis_web_storage_format_time(work->retry_us, "");
		g_autofree gchar *after = g_strdup_printf("A visit to this page asks again after %s; Try again asks now.",
			when);
		g_autofree gchar *again = g_strdup_printf("/music/artists/%" G_GINT64_FORMAT "/fetch", work->id);
		HtmxForm *retry = post_form(request, again);

		htmx_element_set_id(HTMX_ELEMENT(retry), "artist-retry");
		ADD(content, axis_web_storage_text("help", after));
		ADD(retry, submit_button("Try again", NULL));
		ADD(content, retry);
	}
	if (work->asking) {
		ADD(content, artist_fetching_block(work->id));
		ADD(content, music_attribution("artist", work->artist->mbid, FALSE));
		return axis_web_page_respond(request, work->artist->name, HTMX_NODE(content));
	}
	if (work->titles->len == 0 && work->problem != NULL) {
		ADD(content, music_attribution("artist", work->artist->mbid, FALSE));
		return axis_web_page_respond(request, work->artist->name, HTMX_NODE(content));
	}
	if (work->titles->len == 0) {
		ADD(content, axis_web_storage_text("no-results", work->admin ? "MusicBrainz lists no album of this artist." :
			"No album of this artist is known yet."));
		ADD(content, music_attribution("artist", work->artist->mbid, FALSE));
		return axis_web_page_respond(request, work->artist->name, HTMX_NODE(content));
	}
	if (!work->whole)
		ADD(content, axis_web_storage_text("help", "MusicBrainz's list was not read to its end, so the artist may "
			"have albums that are not shown."));
	action = g_strdup_printf("/music/artists/%" G_GINT64_FORMAT "/add", work->id);
	if (work->admin) {
		form = post_form(request, action);
		htmx_element_add_class(HTMX_ELEMENT(form), "pick-form");
		htmx_element_set_id(HTMX_ELEMENT(form), "artist-add");
		list_parent = HTMX_NODE(form);
	} else {
		list_parent = HTMX_NODE(content);
	}
	for (g = 0; g < AXIS_MUSIC_N_GROUPS; g++) {
		HtmxNode *part = artist_group(work, g, &offered);

		if (part != NULL)
			ADD(list_parent, part);
	}
	if (form != NULL) {
		if (offered > 0) {
			HtmxNode *card = card_new("Add the ticked albums");
			HtmxDiv *choices = htmx_div_new();

			htmx_element_add_class(HTMX_ELEMENT(choices), "inline-form");
			ADD(choices, profile_field(work->profiles, work->profile_id, "artist-profile"));
			ADD(choices, folder_field(work->folders, work->root_id, "artist-root"));
			ADD(choices, submit_button("Add these albums", "button-primary"));
			ADD(card, choices);
			ADD(form, card);
		} else {
			ADD(form, axis_web_storage_text("help", "Every album listed is in Music already."));
		}
		ADD(content, form);
	}
	ADD(content, music_attribution("artist", work->artist->mbid, FALSE));
	return axis_web_page_respond(request, work->artist->name, HTMX_NODE(content));
}

static HtmxResponse *
handle_artist(HtmxRequest *request, GHashTable *params, gpointer user_data)
{
	ArtistWork *work;
	gint64 id = param_id(params);

	if (id <= 0)
		return axis_web_error_respond(request, 404, "Not found", "There is nothing at this address.");
	work = g_new0(ArtistWork, 1);
	work->id = id;
	work->root_id = -1;
	work->admin = axis_web_request_is_admin(request);
	return axis_music_web_dispatch(user_data, request, artist_run, artist_done, work, artist_work_free);
}

/* Tick all or Untick all of one type: the artist's page again, with the
 * form as it was sent and that type's boxes changed.  Nothing is stored. */
static HtmxResponse *
handle_artist_ticks(HtmxRequest *request, GHashTable *params, gpointer user_data)
{
	const gchar *tick = htmx_request_get_form_value(request, "tick");
	const gchar *root = htmx_request_get_form_value(request, "root");
	g_autoptr(GArray) ids = NULL;
	ArtistWork *work;
	gint64 id = param_id(params);
	guint i;

	if (id <= 0)
		return axis_web_error_respond(request, 404, "Not found", "There is nothing at this address.");
	if (tick == NULL || tick[0] < '0' || tick[0] >= '0' + AXIS_MUSIC_N_GROUPS || (strcmp(tick + 1, "-all") != 0 &&
	    strcmp(tick + 1, "-none") != 0))
		return axis_web_error_respond(request, 400, "Not ticked", "Choose the type to tick or untick on the artist's "
			"page.");
	if (!form_ids(request, "album-", MAX_LISTED, &ids))
		return axis_web_error_respond(request, 400, "Not ticked", "Too many albums were ticked.");
	work = g_new0(ArtistWork, 1);
	work->id = id;
	work->admin = TRUE;
	work->profile_id = number_of(htmx_request_get_form_value(request, "profile"));
	work->root_id = root != NULL ? number_of(root) : -1;
	work->tick_group = (guint)(tick[0] - '0');
	work->tick_all = strcmp(tick + 1, "-all") == 0;
	work->ticks = g_hash_table_new_full(g_int64_hash, g_int64_equal, g_free, NULL);
	for (i = 0; i < ids->len; i++) {
		gint64 *ticked = g_new(gint64, 1);

		*ticked = g_array_index(ids, gint64, i);
		g_hash_table_add(work->ticks, ticked);
	}
	return axis_music_web_dispatch(user_data, request, artist_run, artist_done, work, artist_work_free);
}

/* The part polled: asks nothing.  Once the look-up ended the page is drawn
 * again, with the list or with why there is none. */
static HtmxResponse *
handle_artist_fetching(HtmxRequest *request, GHashTable *params, gpointer user_data)
{
	g_autoptr(HtmxNode) block = NULL;
	HtmxResponse *response;
	gint64 id = param_id(params);

	if (id <= 0)
		return axis_web_error_respond(request, 404, "Not found", "There is nothing at this address.");
	block = artist_fetching_block(id);
	response = part_respond(block);
	if (!axis_music_lookup_artist_running(user_data, id))
		htmx_response_add_header(response, "HX-Refresh", "true");
	return response;
}

/* ── Format profiles ────────────────────────────────────────────── */

typedef struct
{
	GPtrArray *profiles;
	gint64     default_id;
	/* What a form posted. */
	gboolean   saving;
	gint64     id;
	gchar     *wait;	/* nullable: the form had no wait */
	gchar     *words;
	gboolean   found;
	gchar     *refused;	/* why the form was not saved */
	GError    *error;
} ProfilesWork;

static void
profiles_work_free(gpointer data)
{
	ProfilesWork *work = data;

	g_clear_pointer(&work->profiles, g_ptr_array_unref);
	g_free(work->wait);
	g_free(work->words);
	g_free(work->refused);
	g_clear_error(&work->error);
	g_free(work);
}

/* The days of a wait typed in a form: 0 to 365, else -1. */
static gint
wait_of(const gchar *text)
{
	guint64 value = 0;
	g_autofree gchar *typed = text != NULL ? g_strstrip(g_strdup(text)) : NULL;

	if (typed == NULL || typed[0] == '\0' || strlen(typed) > 3 ||
	    !g_ascii_string_to_unsigned(typed, 10, 0, 365, &value, NULL))
		return -1;
	return (gint)value;
}

static void
profiles_run(
	AxisMusic *self,
	gpointer   data
){
	ProfilesWork *work = data;

	if (work->saving) {
		g_autoptr(AxisMusicProfile) profile = NULL;
		g_autoptr(GPtrArray) words = NULL;
		gint wait = -1;

		if (!axis_music_profile_get(self, work->id, &profile, &work->error))
			return;
		work->found = profile != NULL;
		if (profile == NULL)
			return;
		if (work->wait != NULL && (wait = wait_of(work->wait)) < 0)
			work->refused = g_strdup("the wait is a whole number of days from 0 to 365");
		else if (!axis_music_refused_words_read(work->words, &words, &work->refused))
			;
		else if (!axis_music_profile_change(self, work->id, wait, words, &work->found, &work->error))
			return;
	}
	if (axis_music_profiles(self, &work->profiles, &work->error))
		work->default_id = axis_music_default_profile(self, &work->error);
}

/* "FLAC, FLAC 24-bit, ALAC" of @formats from @from to @to. */
static gchar *
formats_text(
	const GPtrArray *formats,
	guint            from,
	guint            to
){
	g_autoptr(GString) text = g_string_new(NULL);
	guint i;

	for (i = from; i < to && i < formats->len; i++)
		g_string_append_printf(text, "%s%s", i > from ? ", " : "", (const gchar *)g_ptr_array_index(formats, i));
	return g_string_free(g_steal_pointer(&text), FALSE);
}

/* The words a profile refuses, one a line. */
static gchar *
lines_text(const GPtrArray *words)
{
	g_autoptr(GString) text = g_string_new(NULL);
	guint i;

	for (i = 0; words != NULL && i < words->len; i++)
		g_string_append_printf(text, "%s%s", i > 0 ? "\n" : "", (const gchar *)g_ptr_array_index(words, i));
	return g_string_free(g_steal_pointer(&text), FALSE);
}

/* A profile's form: its wait, when it has a format it does not prefer, and
 * the words it refuses; what was typed again when it was refused. */
static HtmxNode *
profile_form(
	HtmxRequest            *request,
	const ProfilesWork     *work,
	const AxisMusicProfile *profile
){
	g_autofree gchar *action = g_strdup_printf("/music/profiles/%" G_GINT64_FORMAT, profile->id);
	g_autofree gchar *wait_id = g_strdup_printf("music-profile-%" G_GINT64_FORMAT "-wait", profile->id);
	g_autofree gchar *words_id = g_strdup_printf("music-profile-%" G_GINT64_FORMAT "-words", profile->id);
	gboolean typed = work->refused != NULL && work->id == profile->id;
	g_autofree gchar *wait = typed && work->wait != NULL ? g_strdup(work->wait) : g_strdup_printf("%d",
		profile->wait_days);
	g_autofree gchar *words = typed ? g_strdup(work->words != NULL ? work->words : "") :
		lines_text(profile->refused_words);
	HtmxForm *form = post_form(request, action);
	HtmxDiv *field = htmx_div_new();
	HtmxLabel *label = htmx_label_new_for(words_id);
	HtmxTextarea *area = htmx_textarea_new_with_name("words");

	htmx_element_add_class(HTMX_ELEMENT(form), "form");
	if (profile->preferred < profile->formats->len) {
		HtmxDiv *wait_field = htmx_div_new();
		HtmxLabel *wait_label = htmx_label_new_for(wait_id);
		HtmxInput *input = htmx_input_new(HTMX_INPUT_NUMBER);

		htmx_element_add_class(HTMX_ELEMENT(wait_field), "field");
		htmx_node_set_text_content(HTMX_NODE(wait_label), "Wait before one not preferred (days)");
		htmx_element_set_id(HTMX_ELEMENT(input), wait_id);
		htmx_input_set_name(input, "wait");
		htmx_input_set_value(input, wait);
		htmx_element_set_attribute(HTMX_ELEMENT(input), "min", "0");
		htmx_element_set_attribute(HTMX_ELEMENT(input), "max", "365");
		htmx_element_set_attribute(HTMX_ELEMENT(input), "required", "required");
		ADD(wait_field, wait_label);
		ADD(wait_field, input);
		ADD(wait_field, axis_web_storage_text("help", "0 to 365. Counted from the album's first search. Until then "
			"Axis takes only a preferred format; after it, the best format it finds. 0 takes the best found at once."));
		ADD(form, wait_field);
	}
	htmx_element_add_class(HTMX_ELEMENT(field), "field");
	htmx_node_set_text_content(HTMX_NODE(label), "Words never accepted");
	htmx_element_set_id(HTMX_ELEMENT(area), words_id);
	htmx_textarea_set_rows(area, 3);
	htmx_element_set_attribute(HTMX_ELEMENT(area), "spellcheck", "false");
	if (words[0] != '\0')
		htmx_node_set_text_content(HTMX_NODE(area), words);
	ADD(field, label);
	ADD(field, area);
	ADD(field, axis_web_storage_text("help", "A word or a phrase a line, such as karaoke. A release whose name holds "
		"one as a word of its own, in any case, is never taken. At most 50, of up to 50 characters each."));
	ADD(form, field);
	ADD(form, submit_button("Save the profile", "button-primary"));
	return HTMX_NODE(form);
}

static HtmxResponse *
profiles_done(
	AxisMusic   *self,
	HtmxRequest *request,
	gpointer     data
){
	ProfilesWork *work = data;
	g_autoptr(HtmxDiv) content = htmx_div_new();
	guint i;

	if (work->error != NULL)
		return axis_web_internal_error(request, work->error);
	if (work->saving && !work->found)
		return axis_web_error_respond(request, 404, "Not found", "There is no format profile at this address.");
	if (work->saving && work->refused == NULL) {
		g_autofree gchar *place = g_strdup_printf("music-profile-%" G_GINT64_FORMAT, work->id);

		return axis_web_place_redirect(request, "/music/profiles", "saved", place);
	}
	ADD(content, heading(1, "Format profiles"));
	ADD(content, axis_web_page_intro("What an album may be fetched as. The formats a profile prefers are taken first; "
		"one it accepts but does not prefer is taken only after the album has been searched for the profile's wait "
		"without a preferred one. Axis never replaces a file by itself. MP3 first prefers MP3 V0 and MP3 320, which "
		"play everywhere with nothing to convert, and takes FLAC only when no such MP3 is found within its wait, 1 "
		"day unless you change it. These profiles come with Axis: you can change each one's wait and the words it "
		"never accepts. Which formats each takes, and in what order, is fixed."));
	if (work->refused != NULL) {
		g_autofree gchar *text = g_strdup_printf("Not saved: %s.", work->refused);

		ADD(content, axis_web_storage_text("notice notice-warning", text));
	}
	if (g_strcmp0(htmx_request_get_query_param(request, "done"), "saved") == 0)
		ADD(content, axis_web_storage_text("notice notice-ok", "Saved. The next search of each album decides by it; "
			"a release already chosen stays chosen."));
	for (i = 0; i < work->profiles->len; i++) {
		const AxisMusicProfile *profile = g_ptr_array_index(work->profiles, i);
		g_autofree gchar *preferred = formats_text(profile->formats, 0, profile->preferred);
		g_autofree gchar *accepted = formats_text(profile->formats, profile->preferred, profile->formats->len);
		g_autofree gchar *wait = g_strdup_printf("%d %s", profile->wait_days, profile->wait_days == 1 ? "day" : "days");
		g_autofree gchar *title = g_strdup_printf("%s%s", profile->name, profile->id == work->default_id ?
			" (new albums take it)" : "");
		g_autofree gchar *kept = axis_music_kept_text(profile->formats, profile->kept_as);
		g_autofree gchar *place = g_strdup_printf("music-profile-%" G_GINT64_FORMAT, profile->id);
		g_autofree gchar *words = formats_text(profile->refused_words, 0, profile->refused_words->len);
		HtmxNode *card = card_new(title);
		HtmxNode *facts = axis_web_browser_facts_new();

		htmx_element_set_id(HTMX_ELEMENT(card), place);
		axis_web_browser_fact(facts, "Preferred, in order", preferred);
		axis_web_browser_fact(facts, "Also accepted", accepted[0] != '\0' ? accepted : "Nothing else");
		if (accepted[0] != '\0')
			axis_web_browser_fact(facts, "Wait before one not preferred", wait);
		axis_web_browser_fact(facts, "Kept as", kept);
		axis_web_browser_fact(facts, "A release that names no format", profile->unstated_ok ? "Accepted" :
			"Not accepted");
		axis_web_browser_fact(facts, "Words never accepted", words[0] != '\0' ? words : "None");
		ADD(card, facts);
		if (axis_music_kept_converts(profile->kept_as))
			ADD(card, axis_web_storage_text("help", "Converting at import comes in a later version of Axis. Until "
				"then, the files of a format to be converted are kept as fetched."));
		ADD(card, profile_form(request, work, profile));
		ADD(content, card);
	}
	return axis_web_page_respond(request, "Format profiles", HTMX_NODE(content));
}

static HtmxResponse *
handle_profiles(HtmxRequest *request, GHashTable *params, gpointer user_data)
{
	return axis_music_web_dispatch(user_data, request, profiles_run, profiles_done, g_new0(ProfilesWork, 1),
		profiles_work_free);
}

static HtmxResponse *
handle_profile_save(HtmxRequest *request, GHashTable *params, gpointer user_data)
{
	ProfilesWork *work;
	gint64 id = param_id(params);
	const gchar *wait = htmx_request_get_form_value(request, "wait");
	const gchar *words = htmx_request_get_form_value(request, "words");

	if (id <= 0)
		return axis_web_error_respond(request, 404, "Not found", "There is nothing at this address.");
	work = g_new0(ProfilesWork, 1);
	work->saving = TRUE;
	work->id = id;
	work->wait = wait != NULL ? g_strdup(wait) : NULL;
	work->words = g_strdup(words != NULL ? words : "");
	return axis_music_web_dispatch(user_data, request, profiles_run, profiles_done, work, profiles_work_free);
}

/* ── Music settings ─────────────────────────────────────────────── */

typedef struct
{
	/* What a form posted (nullable each). */
	gchar           *naming;
	gchar           *profile;
	gchar           *contact;
	gchar           *tags;		/* "true" or "false": the Tags card's */
	gchar           *keep;		/* what Fix tags keeps, one group a line */
	gchar           *room_share;
	gboolean         saving;
	gchar           *refused;	/* why a value was refused */
	AxisMusicNaming  chosen;
	gboolean         naming_set;
	gchar           *contact_now;
	gboolean         tags_now;
	GPtrArray       *profiles;
	gint64           default_id;
	AxisMetaProviderStatus status;
	gboolean         have_status;
	guint64          held;		/* what Fix tags keeps in the recycle folders */
	AxisMusicWebSoulseek *soulseek;	/* (nullable) its card */
	GError          *error;
} SettingsWork;

static void
settings_work_free(gpointer data)
{
	SettingsWork *work = data;

	g_free(work->naming);
	g_free(work->profile);
	g_free(work->contact);
	g_free(work->tags);
	g_free(work->keep);
	g_free(work->room_share);
	g_free(work->refused);
	g_free(work->contact_now);
	g_clear_pointer(&work->soulseek, axis_music_web_soulseek_free);
	g_clear_pointer(&work->profiles, g_ptr_array_unref);
	if (work->have_status)
		axis_meta_provider_status_clear(&work->status);
	g_clear_error(&work->error);
	g_free(work);
}

/* The provider of music's status, from the metadata layer. */
static gboolean
music_status(
	AxisMusic              *self,
	AxisMetaProviderStatus *status
){
	const AxisMetaProviderInfo *info = axis_music_provider(self);
	guint i;

	for (i = 0; info != NULL && i < axis_meta_n_providers(self->meta); i++) {
		if (axis_meta_provider_at(self->meta, i) == info) {
			axis_meta_provider_status(self->meta, i, status);
			return TRUE;
		}
	}
	return FALSE;
}

static void
settings_run(
	AxisMusic *self,
	gpointer   data
){
	SettingsWork *work = data;

	if (work->saving && self->settings != NULL) {
		AxisSettingChange changes[6];
		g_autoptr(GPtrArray) problems = NULL;
		g_autoptr(GError) local = NULL;
		guint n = 0;

		memset(changes, 0, sizeof(changes));
		if (work->naming != NULL) {
			changes[n].key = AXIS_MUSIC_SETTING_NAMING;
			changes[n++].text = work->naming;
		}
		if (work->profile != NULL) {
			changes[n].key = AXIS_MUSIC_SETTING_DEFAULT_PROFILE;
			changes[n++].text = work->profile;
		}
		if (work->contact != NULL) {
			changes[n].key = AXIS_MUSIC_SETTING_CONTACT;
			changes[n++].text = work->contact;
		}
		if (work->tags != NULL) {
			changes[n].key = AXIS_MUSIC_SETTING_TAGS_AT_IMPORT;
			changes[n++].text = work->tags;
		}
		if (work->keep != NULL) {
			changes[n].key = AXIS_MUSIC_SETTING_FIX_TAGS_KEEP;
			changes[n++].text = work->keep;
		}
		if (work->room_share != NULL) {
			changes[n].key = AXIS_MUSIC_SETTING_FIX_TAGS_ROOM_SHARE;
			changes[n++].text = work->room_share;
		}
		if (n > 0 && !axis_settings_set_many(self->settings, changes, n, NULL, &problems, &local)) {
			if (!g_error_matches(local, AXIS_ERROR, AXIS_ERROR_SETTING)) {
				work->error = g_steal_pointer(&local);
				return;
			}
			work->refused = g_strdup(local->message);
		}
	}
	work->chosen = axis_music_naming_get(self);
	work->naming_set = self->settings != NULL && axis_settings_is_set(self->settings, AXIS_MUSIC_SETTING_NAMING);
	work->contact_now = self->settings != NULL ? axis_settings_get_string(self->settings, AXIS_MUSIC_SETTING_CONTACT) :
		NULL;
	work->tags_now = axis_music_tags_at_import(self);
	if (!axis_music_profiles(self, &work->profiles, &work->error))
		return;
	work->default_id = axis_music_default_profile(self, &work->error);
	work->have_status = music_status(self, &work->status);
	if (work->error == NULL)
		(void)axis_music_fix_held_all(self, &work->held, &work->error);
	if (work->error == NULL && self->downloads != NULL)
		work->soulseek = axis_music_web_soulseek_load(self, &work->error);
}

static HtmxNode *
naming_card(
	HtmxRequest  *request,
	SettingsWork *work
){
	HtmxNode *card = card_new("How albums are named");
	HtmxForm *form = post_form(request, "/music/settings");
	HtmxFieldset *set = htmx_fieldset_new();
	HtmxLegend *legend = htmx_legend_new();
	guint i;

	htmx_element_set_id(HTMX_ELEMENT(card), "naming");
	ADD(card, axis_web_storage_text("help", work->naming_set ? "How Axis names an album's folder and its files in a "
		"Music folder. A change applies to what Axis files from then on: nothing already in a library is renamed or "
		"moved." : "Choose how Axis names an album's folder and its files in a Music folder, before it files any. "
		"Until you choose, it uses the first. A change later applies to what Axis files from then on: nothing already "
		"in a library is renamed or moved."));
	htmx_node_set_text_content(HTMX_NODE(legend), "Naming");
	ADD(set, legend);
	for (i = 0; i < AXIS_MUSIC_N_NAMINGS; i++) {
		g_autofree gchar *id = g_strdup_printf("music-naming-%u", i);
		HtmxDiv *choice = htmx_div_new();
		HtmxInput *radio = htmx_input_new(HTMX_INPUT_RADIO);
		HtmxLabel *label = htmx_label_new_for(id);

		htmx_element_add_class(HTMX_ELEMENT(choice), "field-check");
		htmx_element_set_id(HTMX_ELEMENT(radio), id);
		htmx_input_set_name(radio, "naming");
		htmx_input_set_value(radio, axis_music_naming_value(i));
		if (i == (guint)work->chosen)
			htmx_element_set_attribute(HTMX_ELEMENT(radio), "checked", "checked");
		ADD(choice, radio);
		htmx_node_set_text_content(HTMX_NODE(label), axis_music_naming_label(i));
		ADD(choice, label);
		ADD(choice, text_node(HTMX_NODE(htmx_p_new()), "help naming-example", axis_music_naming_example(i)));
		ADD(set, choice);
	}
	ADD(form, set);
	ADD(form, submit_button("Save the naming", "button-primary"));
	ADD(card, form);
	return card;
}

static HtmxNode *
profile_card(
	HtmxRequest  *request,
	SettingsWork *work
){
	HtmxNode *card = card_new("New albums");
	HtmxForm *form = post_form(request, "/music/settings");

	htmx_element_set_id(HTMX_ELEMENT(card), "new-albums");
	ADD(card, axis_web_storage_text("help", "The format profile an album takes when the form that adds it names none. "
		"The Add page and an artist's page choose it first."));
	ADD(form, profile_field(work->profiles, work->default_id, "music-default-profile"));
	ADD(form, submit_button("Save the profile", "button-primary"));
	ADD(card, form);
	return card;
}

/* Whether imports write the songs' tags (design.md section 8). */
static HtmxNode *
tags_card(
	HtmxRequest  *request,
	SettingsWork *work
){
	HtmxNode *card = card_new("Tags");
	HtmxForm *form = post_form(request, "/music/settings");
	HtmxDiv *choice = htmx_div_new();
	HtmxInput *box = htmx_input_new(HTMX_INPUT_CHECKBOX);
	HtmxLabel *label = htmx_label_new_for("music-tags");

	htmx_element_set_id(HTMX_ELEMENT(card), "tags");
	ADD(card, axis_web_storage_text("help", "When this is on, each MP3 or FLAC song an import files gets its tags "
		"from MusicBrainz and the release it matched: titles, artists, track and disc numbers, dates, and "
		"MusicBrainz's ids. Axis writes them into a new file that keeps every other byte of the download's, its "
		"audio, pictures and other tags among them, and checks the new file byte for byte before it takes the "
		"song's name. A song that fails the check is filed as it came, and its album's page says why. Ogg Vorbis, "
		"Opus and M4A songs are filed as they came. An import never writes into a file that is already in your "
		"library."));
	ADD(form, hidden("tags_form", "yes"));
	htmx_element_add_class(HTMX_ELEMENT(choice), "field-check");
	htmx_element_set_id(HTMX_ELEMENT(box), "music-tags");
	htmx_input_set_name(box, "tags");
	htmx_input_set_value(box, "yes");
	if (work->tags_now)
		htmx_element_set_attribute(HTMX_ELEMENT(box), "checked", "checked");
	ADD(choice, box);
	htmx_node_set_text_content(HTMX_NODE(label), "Write tags at import");
	ADD(choice, label);
	ADD(form, choice);
	ADD(form, submit_button("Save the tags setting", "button-primary"));
	ADD(card, form);
	return card;
}

static HtmxNode *
musicbrainz_card(
	HtmxRequest  *request,
	SettingsWork *work
){
	HtmxNode *card = card_new("MusicBrainz");
	HtmxForm *form = post_form(request, "/music/settings");
	gboolean none = work->contact_now == NULL || work->contact_now[0] == '\0';
	HtmxP *rules = htmx_p_new();

	htmx_element_set_id(HTMX_ELEMENT(card), "musicbrainz");
	ADD(card, axis_web_storage_text("help", "MusicBrainz gives the details of artists and albums, and the Cover Art "
		"Archive their covers. Axis asks MusicBrainz at most once a second for the whole installation, as its rules "
		"ask, and names a contact in each request."));
	if (none)
		ADD(card, axis_web_storage_text("notice", "No contact is set, so Axis names the Axis project's address. Set "
			"an e-mail address or a web page of your own: MusicBrainz asks programs for one, to reach the person who "
			"runs them when something goes wrong."));
	htmx_element_add_class(HTMX_ELEMENT(rules), "help");
	ADD(rules, text_node(HTMX_NODE(htmx_span_new()), NULL, "Why a contact is asked for: "));
	ADD(rules, outside_link(AXIS_META_MUSICBRAINZ_RULES_URL, "MusicBrainz's rules for its web service"));
	ADD(rules, text_node(HTMX_NODE(htmx_span_new()), NULL, "."));
	ADD(card, rules);
	ADD(form, axis_web_storage_text_field("music-contact", "Contact for MusicBrainz", "contact", none ? "" :
		work->contact_now, "music@example.org", "An e-mail address, or the address of a web page of yours. It goes "
		"to MusicBrainz and its Cover Art Archive, and nowhere else. Leave it empty to name the project's address."));
	ADD(form, submit_button("Save the contact", "button-primary"));
	ADD(card, form);
	if (work->have_status && work->status.unreadable_us != 0 &&
	    work->status.unreadable_runs >= UNREADABLE_NOTICE_RUNS) {
		g_autofree gchar *why = axis_library_text_clean(work->status.unreadable_why != NULL ?
			work->status.unreadable_why : "it was not of the shape that Axis reads", UNREADABLE_NOTICE_CHARS);
		g_autofree gchar *text = g_strdup_printf("MusicBrainz's last %u answers could not be read: %s. The details "
			"stored before are shown; a newer version of Axis may be needed.", work->status.unreadable_runs, why);

		ADD(card, axis_web_storage_text("notice notice-warning", text));
	}
	return card;
}

static HtmxResponse *
settings_done(
	AxisMusic   *self,
	HtmxRequest *request,
	gpointer     data
){
	SettingsWork *work = data;
	g_autoptr(HtmxDiv) content = htmx_div_new();

	if (work->error != NULL)
		return axis_web_internal_error(request, work->error);
	if (work->saving && work->refused == NULL)
		return axis_web_place_redirect(request, "/music/settings", "saved", work->naming != NULL ? "naming" :
			work->profile != NULL ? "new-albums" : work->tags != NULL ? "tags" :
			work->keep != NULL ? "fix-tags-keep" : "musicbrainz");
	ADD(content, heading(1, "Music settings"));
	ADD(content, axis_web_page_intro("How albums are named in your Music folders, the profile new albums take, "
		"whether imports write the songs' tags, whether Axis searches Soulseek, whether Axis may fix the tags of files in your library or rename them, and how Axis "
		"asks MusicBrainz."));
	if (work->refused != NULL) {
		g_autofree gchar *text = g_strdup_printf("Not saved: %s.", work->refused);

		ADD(content, axis_web_storage_text("notice notice-warning", text));
	}
	if (g_strcmp0(htmx_request_get_query_param(request, "done"), "saved") == 0)
		ADD(content, axis_web_storage_text("notice notice-ok", "Saved."));
	/* The naming first: it is what to choose before anything is filed. */
	ADD(content, naming_card(request, work));
	ADD(content, profile_card(request, work));
	ADD(content, tags_card(request, work));
	if (work->soulseek != NULL)
		ADD(content, axis_music_web_soulseek_card(request, work->soulseek));
	ADD(content, axis_music_web_fix_card(self, request, work->held));
	ADD(content, axis_music_web_fix_keep_card(self, request, work->refused != NULL && work->keep != NULL));
	ADD(content, axis_music_web_move_switch_card(self, request));
	ADD(content, musicbrainz_card(request, work));
	return axis_web_page_respond(request, "Music settings", HTMX_NODE(content));
}

static HtmxResponse *
start_settings(
	HtmxRequest *request,
	gpointer     user_data,
	gboolean     saving
){
	SettingsWork *work = g_new0(SettingsWork, 1);

	work->saving = saving;
	if (saving) {
		const gchar *naming = htmx_request_get_form_value(request, "naming");
		const gchar *profile = htmx_request_get_form_value(request, "profile");
		const gchar *contact = htmx_request_get_form_value(request, "contact");

		work->naming = naming != NULL ? g_strdup(naming) : NULL;
		work->profile = profile != NULL ? g_strdup(profile) : NULL;
		work->contact = contact != NULL ? g_strstrip(g_strdup(contact)) : NULL;
		/* (A box not ticked posts nothing: the card's hidden field says the
		 * post is its.) */
		if (htmx_request_get_form_value(request, "tags_form") != NULL)
			work->tags = g_strdup(htmx_request_get_form_value(request, "tags") != NULL ? "true" : "false");
		if (htmx_request_get_form_value(request, "keep_form") != NULL) {
			const gchar *share = htmx_request_get_form_value(request, "room_share");

			work->keep = axis_music_web_fix_keep_posted(request);
			work->room_share = share != NULL ? g_strstrip(g_strdup(share)) : NULL;
		}
	}
	return axis_music_web_dispatch(user_data, request, settings_run, settings_done, work, settings_work_free);
}

static HtmxResponse *
handle_settings(HtmxRequest *request, GHashTable *params, gpointer user_data)
{
	return start_settings(request, user_data, FALSE);
}

static HtmxResponse *
handle_settings_save(HtmxRequest *request, GHashTable *params, gpointer user_data)
{
	return start_settings(request, user_data, TRUE);
}

/* ── The actions ────────────────────────────────────────────────── */

typedef enum
{
	ACT_ADD,
	ACT_ADD_MANY,
	ACT_EDIT,
	ACT_SWITCH,
	ACT_RELEASE,
	ACT_REMOVE,
	ACT_FETCH,		/* an album's releases: Try again */
	ACT_ARTIST_FETCH,	/* an artist's list: Try again */
	ACT_SEARCH,		/* Search now */
	ACT_UNBLOCK,		/* a release off the blocklist */
	ACT_FILE_HELD,		/* File these songs: the album's import's question answered */
	ACT_RETRY_HELD		/* Retry the import: the album's import, of a question filing does not answer */
} Act;

typedef struct
{
	Act        act;
	gint64     id;		/* the album; the artist (add many) */
	gint64     title_id;
	gint64     profile_id;
	gint64     root_id;
	gboolean   root_given;
	gboolean   on;
	gint64     release_id;
	gint64     accept;	/* release: the tracks with a song that a person said yes to, or G_MAXINT64 */
	gint64     songs;	/* out: release: how many it would leave */
	gint64     entry_id;	/* unblock: the blocklist's entry */
	gint64     import_id;	/* file held, retry held: the import the page showed */
	gchar     *question;	/* file held: the token of the question it showed */
	gchar     *how;		/* file held (stage 4): beside, own, or NULL */
	AxisAlbumFacts *facts;	/* out: file held, its question changed: the album as it is */
	AxisMusicAsked asked;	/* out: search */
	GArray    *picks;	/* add many: title ids */
	gchar     *user;
	gint64     album_id;	/* out: the album added, or the one managed already */
	guint      added;	/* out: add many */
	GError    *error;
} ActWork;

static void
act_work_free(gpointer data)
{
	ActWork *work = data;

	g_clear_pointer(&work->picks, g_array_unref);
	g_free(work->user);
	g_free(work->question);
	g_free(work->how);
	g_clear_pointer(&work->facts, axis_album_facts_free);
	g_clear_error(&work->error);
	g_free(work);
}

static void
act_run(
	AxisMusic *self,
	gpointer   data
){
	ActWork *work = data;

	/* No folder chosen (an Add from a card): the only one, when there is
	 * exactly one. */
	if ((work->act == ACT_ADD || work->act == ACT_ADD_MANY) && !work->root_given) {
		g_autoptr(GPtrArray) folders = NULL;

		if (!axis_music_folders(self, &folders, &work->error))
			return;
		if (folders->len == 1)
			work->root_id = ((const AxisMusicFolder *)g_ptr_array_index(folders, 0))->id;
	}
	switch (work->act) {
	case ACT_ADD:
		{
			AxisMusicAdd add;

			memset(&add, 0, sizeof(add));
			add.title_id = work->title_id;
			add.profile_id = work->profile_id;
			add.root_id = work->root_id;
			/* (Its releases are fetched by a job, after the answer.) */
			(void)axis_music_add(self, &add, work->user, &work->album_id, &work->error);
		}
		break;
	case ACT_ADD_MANY:
		(void)axis_music_add_many(self, work->id, work->picks, work->profile_id, work->root_id, work->user,
			&work->added, &work->error);
		break;
	case ACT_FETCH:
		{
			g_autoptr(AxisAlbumFacts) facts = NULL;

			if (!axis_music_get(self, work->id, &facts, &work->error))
				break;
			if (facts == NULL) {
				g_set_error_literal(&work->error, AXIS_MUSIC_ERROR, AXIS_MUSIC_ERROR_NOT_FOUND,
					"there is no such album in Music");
				break;
			}
			/* (Fetched since: nothing to ask; the page shows them.) */
			if (!facts->releases_fetched)
				(void)axis_music_queue_releases(self, facts->title_id, &work->error);
		}
		break;
	case ACT_ARTIST_FETCH:
		{
			g_autoptr(AxisMetaMusicArtist) artist = NULL;

			if (!axis_meta_music_load_artist(self->meta, work->id, NULL, &artist, &work->error))
				break;
			if (artist == NULL) {
				g_set_error_literal(&work->error, AXIS_MUSIC_ERROR, AXIS_MUSIC_ERROR_NOT_FOUND, "there is no such artist");
				break;
			}
			/* Its page asks again, as the failure is forgotten. */
			axis_music_forget_failure(self, AXIS_MUSIC_FAILED_ARTIST, work->id);
		}
		break;
	case ACT_EDIT:
		(void)axis_music_edit(self, work->id, work->profile_id, work->root_id, work->user, &work->error);
		break;
	case ACT_SWITCH:
		(void)axis_music_set_switch(self, work->id, work->on, work->user, &work->error);
		break;
	case ACT_RELEASE:
		(void)axis_music_choose_release_asked(self, work->id, work->release_id, work->accept, &work->songs, work->user,
			&work->error);
		break;
	case ACT_SEARCH:
		(void)axis_music_ask_search(self, work->id, FALSE, work->user, &work->asked, &work->error);
		break;
	case ACT_UNBLOCK:
		(void)axis_music_unblock(self, work->id, work->entry_id, work->user, &work->error);
		break;
	case ACT_FILE_HELD:
		/* A question that changed: the page again, as the album is now. */
		if (!axis_music_file_held(self, work->id, work->import_id, work->question, work->how, work->user,
		        &work->error) &&
		    g_error_matches(work->error, AXIS_MUSIC_ERROR, AXIS_MUSIC_ERROR_EXPIRED))
			(void)axis_music_get(self, work->id, &work->facts, NULL);
		break;
	case ACT_RETRY_HELD:
		(void)axis_music_retry_held(self, work->id, work->import_id, work->user, &work->error);
		break;
	default:
		(void)axis_music_remove(self, work->id, work->user, &work->error);
		break;
	}
}

/* A release that would leave the album with fewer of its songs than before:
 * what would be, first, and nothing is changed until the yes. */
static HtmxResponse *
release_asked(
	HtmxRequest   *request,
	const ActWork *work
){
	g_autoptr(HtmxDiv) content = htmx_div_new();
	g_autoptr(AxisWebActionRow) row = NULL;
	g_autofree gchar *back = album_href(work->id);
	g_autofree gchar *action = g_strdup_printf("/music/albums/%" G_GINT64_FORMAT "/release", work->id);
	g_autofree gchar *release = g_strdup_printf("%" G_GINT64_FORMAT, work->release_id);
	g_autofree gchar *songs = g_strdup_printf("%" G_GINT64_FORMAT, work->songs);
	const gchar *title = work->release_id != 0 ? "Choose this release?" : "Use the reference release?";
	HtmxNode *form;

	ADD(content, heading(1, title));
	ADD(content, axis_web_storage_text(NULL, work->error->message));
	ADD(content, axis_web_storage_text(NULL, "Nothing has changed yet. No file is moved or changed by the choice, and you "
		"can go back to the release that counts now afterwards."));
	row = axis_web_action_row_new(request);
	axis_web_action_row_link(row, AXIS_WEB_ACTION_PLAIN, back, "Keep the release that counts now");
	form = axis_web_action_row_post(row, AXIS_WEB_ACTION_MAIN, action, work->release_id != 0 ? "Choose this release" :
		"Use the reference release");
	ADD(form, hidden("release", release));
	ADD(form, hidden("confirm", "yes"));
	ADD(form, hidden("songs", songs));
	ADD(content, axis_web_action_row_end(g_steal_pointer(&row)));
	return axis_web_page_respond(request, title, HTMX_NODE(content));
}

static HtmxResponse *
act_done(
	AxisMusic   *self,
	HtmxRequest *request,
	gpointer     data
){
	ActWork *work = data;
	g_autofree gchar *location = NULL;
	const gchar *headings[] = { "Not added", "Not added", "Not saved", "Not saved", "Not saved", "Not removed",
		"Not asked", "Not asked", "Not searched", "Not taken off", "Not filed", "Not retried" };

	if (work->error != NULL) {
		g_autofree gchar *message = NULL;
		guint status;

		if (work->error->domain != AXIS_MUSIC_ERROR)
			return axis_web_internal_error(request, work->error);
		if (work->error->code == AXIS_MUSIC_ERROR_ASK)
			return release_asked(request, work);
		message = g_strdup_printf("%c%s.", g_ascii_toupper(work->error->message[0]), work->error->message + 1);
		if (work->act == ACT_FILE_HELD && work->error->code == AXIS_MUSIC_ERROR_EXPIRED && work->facts != NULL) {
			/* The question as it is now, to answer or not. */
			AlbumWork shown;

			memset(&shown, 0, sizeof(shown));
			shown.id = work->id;
			shown.admin = TRUE;
			shown.facts = work->facts;
			shown.changed = TRUE;
			shown.how = work->how;
			return file_held_done(self, request, &shown);
		}
		if (work->error->code == AXIS_MUSIC_ERROR_EXISTS && work->album_id > 0) {
			/* Refused, with the way to the album that is managed. */
			g_autoptr(HtmxDiv) content = htmx_div_new();
			g_autofree gchar *href = album_href(work->album_id);
			HtmxResponse *response;
			HtmxP *line = htmx_p_new();

			ADD(content, heading(1, "Not added"));
			ADD(content, axis_web_storage_text(NULL, message));
			ADD(line, axis_web_browser_link(href, "Open the album"));
			ADD(content, line);
			response = axis_web_page_respond(request, "Not added", HTMX_NODE(content));
			htmx_response_set_status(response, 409);
			return response;
		}
		status = work->error->code == AXIS_MUSIC_ERROR_NOT_FOUND ? 404 :
			work->error->code == AXIS_MUSIC_ERROR_INVALID ? 400 :
			work->error->code == AXIS_MUSIC_ERROR_UNUSABLE ? 503 : 409;
		return axis_web_error_respond(request, status, headings[work->act], message);
	}
	switch (work->act) {
	case ACT_ADD:
		axis_web_storage_audit(request, "album %" G_GINT64_FORMAT " added", work->album_id);
		location = album_href(work->album_id);
		return axis_web_place_redirect(request, location, "added", NULL);
	case ACT_ADD_MANY:
		axis_web_storage_audit(request, "%u albums of artist %" G_GINT64_FORMAT " added", work->added, work->id);
		location = artist_href(work->id);
		return axis_web_place_redirect(request, location, "added-many", NULL);
	case ACT_EDIT:
		axis_web_storage_audit(request, "album %" G_GINT64_FORMAT " changed", work->id);
		location = album_href(work->id);
		return axis_web_place_redirect(request, location, "saved", "settings");
	case ACT_SWITCH:
		axis_web_storage_audit(request, "album %" G_GINT64_FORMAT " switched %s", work->id, work->on ? "on" : "off");
		location = album_href(work->id);
		return axis_web_place_redirect(request, location, work->on ? "switched-on" : "switched-off", NULL);
	case ACT_RELEASE:
		axis_web_storage_audit(request, "album %" G_GINT64_FORMAT " release chosen", work->id);
		location = album_href(work->id);
		/* (To the page's top, where what came of it is said.) */
		return axis_web_place_redirect(request, location, "release", NULL);
	case ACT_FETCH:
		axis_web_storage_audit(request, "album %" G_GINT64_FORMAT ": its releases asked for again", work->id);
		location = album_href(work->id);
		return axis_web_place_redirect(request, location, "asking", "releases");
	case ACT_ARTIST_FETCH:
		axis_web_storage_audit(request, "artist %" G_GINT64_FORMAT ": its albums asked for again", work->id);
		location = artist_href(work->id);
		return axis_web_place_redirect(request, location, "asking", NULL);
	case ACT_SEARCH:
		axis_web_storage_audit(request, "album %" G_GINT64_FORMAT ": search asked for", work->id);
		location = album_href(work->id);
		return axis_web_place_redirect(request, location, work->asked == AXIS_MUSIC_ASKED_QUEUED ? "search-queued" :
			work->asked == AXIS_MUSIC_ASKED_RECENT ? "search-recent" : "search-in-hand", "search");
	case ACT_UNBLOCK:
		axis_web_storage_audit(request, "album %" G_GINT64_FORMAT ": blocklist entry %" G_GINT64_FORMAT " removed",
			work->id, work->entry_id);
		location = album_href(work->id);
		return axis_web_place_redirect(request, location, "unblocked", "blocklist");
	case ACT_FILE_HELD:
		axis_web_storage_audit(request, "album %" G_GINT64_FORMAT ": import %" G_GINT64_FORMAT " filed as it is",
			work->id, work->import_id);
		location = album_href(work->id);
		return axis_web_place_redirect(request, location, "filing", "history");
	case ACT_RETRY_HELD:
		axis_web_storage_audit(request, "album %" G_GINT64_FORMAT ": import %" G_GINT64_FORMAT " retried", work->id,
			work->import_id);
		location = album_href(work->id);
		return axis_web_place_redirect(request, location, "retrying", "history");
	default:
		axis_web_storage_audit(request, "album %" G_GINT64_FORMAT " removed", work->id);
		return axis_web_place_redirect(request, "/music", "removed", NULL);
	}
}

/* The ids of the form's fields named @prefix<id> with the value "yes";
 * FALSE when there are more than @most or one is not a number. */
static gboolean
form_ids(
	HtmxRequest  *request,
	const gchar  *prefix,
	guint         most,
	GArray      **out
){
	GHashTable *fields = htmx_request_get_form_data(request);
	GHashTableIter iter;
	gpointer key;
	gpointer value;

	*out = g_array_new(FALSE, FALSE, sizeof(gint64));
	if (fields == NULL)
		return TRUE;
	g_hash_table_iter_init(&iter, fields);
	while (g_hash_table_iter_next(&iter, &key, &value)) {
		gint64 id;

		if (!g_str_has_prefix(key, prefix) || g_strcmp0(value, "yes") != 0)
			continue;
		id = number_of((const gchar *)key + strlen(prefix));
		if (id <= 0 || (*out)->len >= most)
			return FALSE;
		g_array_append_val(*out, id);
	}
	return TRUE;
}

static HtmxResponse *
start_act(
	HtmxRequest *request,
	GHashTable  *params,
	gpointer     user_data,
	Act          act
){
	ActWork *work = g_new0(ActWork, 1);
	const gchar *root = htmx_request_get_form_value(request, "root");

	work->act = act;
	work->user = g_strdup(axis_web_request_get_username(request));
	work->profile_id = number_of(htmx_request_get_form_value(request, "profile"));
	work->root_given = root != NULL;
	work->root_id = number_of(root);
	work->id = param_id(params);
	/* An address whose id is not one names nothing. */
	if (act != ACT_ADD && work->id <= 0) {
		act_work_free(work);
		return axis_web_error_respond(request, 404, "Not found", "There is nothing at this address.");
	}
	switch (act) {
	case ACT_ADD:
		work->title_id = number_of(htmx_request_get_form_value(request, "title"));
		if (work->title_id <= 0) {
			act_work_free(work);
			return axis_web_error_respond(request, 400, "Not added", "Choose an album to add.");
		}
		break;
	case ACT_ADD_MANY:
		if (!form_ids(request, "album-", MAX_PICKS, &work->picks) || work->picks->len == 0) {
			act_work_free(work);
			return axis_web_error_respond(request, 400, "Not added", "Tick the albums to add.");
		}
		break;
	case ACT_EDIT:
		if (work->profile_id <= 0) {
			act_work_free(work);
			return axis_web_error_respond(request, 400, "Not saved", "Choose a format profile.");
		}
		break;
	case ACT_SWITCH:
		work->on = axis_web_storage_form_yes(request, "on");
		break;
	case ACT_RELEASE:
		{
			const gchar *release = htmx_request_get_form_value(request, "release");

			work->release_id = number_of(release);
			/* (What the page before it said that it would leave: another number
			 * by now, or none that can be read, is asked about again.) */
			work->accept = axis_web_storage_form_yes(request, "confirm") ? count_said(htmx_request_get_form_value(request,
				"songs")) : G_MAXINT64;
			if (release == NULL || (work->release_id == 0 && g_strcmp0(release, "0") != 0)) {
				act_work_free(work);
				return axis_web_error_respond(request, 400, "Not saved", "Choose a release of the album.");
			}
		}
		break;
	case ACT_FETCH:
	case ACT_ARTIST_FETCH:
	case ACT_SEARCH:
		break;
	case ACT_UNBLOCK:
		work->entry_id = number_of(params != NULL ? g_hash_table_lookup(params, "entry") : NULL);
		if (work->entry_id <= 0) {
			act_work_free(work);
			return axis_web_error_respond(request, 404, "Not found", "There is nothing at this address.");
		}
		break;
	case ACT_FILE_HELD:
		work->import_id = number_of(htmx_request_get_form_value(request, "import"));
		work->question = g_strdup(htmx_request_get_form_value(request, "question"));
		{
			const gchar *how = htmx_request_get_form_value(request, "how");

			work->how = how != NULL && how[0] != '\0' ? g_strdup(how) : NULL;
		}
		if (work->import_id <= 0 || !axis_web_storage_form_yes(request, "confirm") || work->question == NULL ||
		    strlen(work->question) != 32) {
			act_work_free(work);
			return axis_web_error_respond(request, 400, "Not filed", "Filing a download that waits is confirmed on "
				"the page that says what it does.");
		}
		break;
	case ACT_RETRY_HELD:
		work->import_id = number_of(htmx_request_get_form_value(request, "import"));
		if (work->import_id <= 0) {
			act_work_free(work);
			return axis_web_error_respond(request, 400, "Not retried", "Retry the import from the album's page.");
		}
		break;
	default:
		if (!axis_web_storage_form_yes(request, "confirm")) {
			act_work_free(work);
			return axis_web_error_respond(request, 400, "Not removed", "Removing an album is confirmed on the page "
				"that says what it does.");
		}
		break;
	}
	return axis_music_web_dispatch(user_data, request, act_run, act_done, work, act_work_free);
}

static HtmxResponse *
handle_add(HtmxRequest *request, GHashTable *params, gpointer user_data)
{
	return start_act(request, params, user_data, ACT_ADD);
}

static HtmxResponse *
handle_add_many(HtmxRequest *request, GHashTable *params, gpointer user_data)
{
	return start_act(request, params, user_data, ACT_ADD_MANY);
}

static HtmxResponse *
handle_edit(HtmxRequest *request, GHashTable *params, gpointer user_data)
{
	return start_act(request, params, user_data, ACT_EDIT);
}

static HtmxResponse *
handle_switch(HtmxRequest *request, GHashTable *params, gpointer user_data)
{
	return start_act(request, params, user_data, ACT_SWITCH);
}

static HtmxResponse *
handle_release(HtmxRequest *request, GHashTable *params, gpointer user_data)
{
	return start_act(request, params, user_data, ACT_RELEASE);
}

static HtmxResponse *
handle_remove(HtmxRequest *request, GHashTable *params, gpointer user_data)
{
	return start_act(request, params, user_data, ACT_REMOVE);
}

static HtmxResponse *
handle_album_fetch(HtmxRequest *request, GHashTable *params, gpointer user_data)
{
	return start_act(request, params, user_data, ACT_FETCH);
}

static HtmxResponse *
handle_artist_fetch(HtmxRequest *request, GHashTable *params, gpointer user_data)
{
	return start_act(request, params, user_data, ACT_ARTIST_FETCH);
}

static HtmxResponse *
handle_search(HtmxRequest *request, GHashTable *params, gpointer user_data)
{
	return start_act(request, params, user_data, ACT_SEARCH);
}

static HtmxResponse *
handle_unblock(HtmxRequest *request, GHashTable *params, gpointer user_data)
{
	return start_act(request, params, user_data, ACT_UNBLOCK);
}

static HtmxResponse *
handle_file_held(HtmxRequest *request, GHashTable *params, gpointer user_data)
{
	return start_act(request, params, user_data, ACT_FILE_HELD);
}

static HtmxResponse *
handle_retry_held(HtmxRequest *request, GHashTable *params, gpointer user_data)
{
	return start_act(request, params, user_data, ACT_RETRY_HELD);
}

/* ── A search by hand (web/axis-web-manual.c) ───────────────────── */

static const AxisWebManualLevel manual_levels[] = {
	{ "album", FALSE },
	{ NULL, FALSE }
};

static gboolean
manual_hold(gpointer data)
{
	AxisMusic *self = data;

	if (self->stopping || self->pending >= AXIS_MUSIC_MAX_PENDING || self->acquire == NULL)
		return FALSE;
	axis_music_ref(self);
	self->pending++;
	return TRUE;
}

static void
manual_release(gpointer data)
{
	AxisMusic *self = data;

	self->pending--;
	axis_music_unref(self);
}

static guint
manual_status(const GError *error)
{
	if (error->domain != AXIS_MUSIC_ERROR)
		return 0;
	switch (error->code) {
	case AXIS_MUSIC_ERROR_NOT_FOUND:
		return 404;
	case AXIS_MUSIC_ERROR_INVALID:
		return 400;
	case AXIS_MUSIC_ERROR_FAILED:
		return 502;
	case AXIS_MUSIC_ERROR_UNUSABLE:
		return 503;
	default:
		return 409;
	}
}

static gboolean
manual_read(
	gpointer                   data,
	const AxisWebManualTarget *target,
	AxisWebManualRead         *read,
	GError                   **error
){
	AxisMusic *self = data;
	g_autoptr(AxisAlbumFacts) facts = NULL;

	if (!axis_music_get(self, target->owner_id, &facts, error))
		return FALSE;
	if (facts == NULL) {
		g_set_error_literal(error, AXIS_MUSIC_ERROR, AXIS_MUSIC_ERROR_NOT_FOUND, "there is no such album in Music");
		return FALSE;
	}
	read->title = facts->artist != NULL ? g_strdup_printf("%s by %s", facts->title, facts->artist) :
		g_strdup(facts->title);
	read->what = g_strdup("the album");
	read->back = album_href(facts->id);
	read->automatic = g_strdup_printf("/music/albums/%" G_GINT64_FORMAT "#search", facts->id);
	read->blocklist = g_strdup_printf("/music/albums/%" G_GINT64_FORMAT "#blocklist", facts->id);
	/* (Soulseek's part first: an answer that comes in between is seen by the
	 * part's next look, and not missed.) */
	read->more_free = (GDestroyNotify)axis_music_web_soulseek_look_free;
	read->more = axis_music_web_soulseek_look(self, target->owner_id, error);
	return read->more != NULL && axis_music_get_search(self, target->owner_id, TRUE, &read->search, &read->candidates,
		&read->running, error) && axis_music_web_soulseek_listed(self, target->owner_id, read, error);
}

/* Soulseek answers later than the indexers: its part of the page. */
static HtmxNode *
manual_more(
	HtmxRequest               *request,
	const AxisWebManualTarget *target,
	const AxisWebManualRead   *read
){
	return read->more != NULL ? axis_music_web_soulseek_look_node(request, target->owner_id, read->more, read->search,
		read->candidates, NULL) : NULL;
}

static gboolean
manual_search(
	gpointer                   data,
	const AxisWebManualTarget *target,
	const gchar               *user,
	gboolean                  *created,
	GError                   **error
){
	AxisMusicAsked asked = AXIS_MUSIC_ASKED_IN_HAND;

	/* Nothing new while one is in hand or ended a moment ago. */
	*created = FALSE;
	if (!axis_music_ask_search(data, target->owner_id, TRUE, user, &asked, error))
		return FALSE;
	*created = asked == AXIS_MUSIC_ASKED_QUEUED;
	return TRUE;
}

static gboolean
manual_preview(
	gpointer                   data,
	const AxisWebManualTarget *target,
	gint64                     candidate_id,
	AxisAcquireHandPreview   **preview,
	GError                   **error
){
	return axis_music_hand_preview(data, target->owner_id, candidate_id, preview, error);
}

static gboolean
manual_grab(
	gpointer                    data,
	const AxisWebManualTarget  *target,
	gint64                      candidate_id,
	const AxisAcquireHandTicks *ticks,
	const gchar                *user,
	AxisAcquireHandGrabbed     *grabbed,
	AxisAcquireGrabResult      *result,
	GError                    **error
){
	return axis_music_grab_by_hand(data, target->owner_id, candidate_id, ticks, user, grabbed, result, error);
}

static gboolean
manual_force_preview(
	gpointer                   data,
	const AxisWebManualTarget *target,
	gint64                     candidate_id,
	AxisAcquireHandPreview   **preview,
	GError                   **error
){
	return axis_music_force_preview(data, target->owner_id, candidate_id, preview, error);
}

static gboolean
manual_force_grab(
	gpointer                     data,
	const AxisWebManualTarget   *target,
	gint64                       candidate_id,
	const AxisAcquireForceTicks *ticks,
	const gchar                 *user,
	AxisAcquireHandGrabbed      *grabbed,
	AxisAcquireGrabResult       *result,
	GError                     **error
){
	return axis_music_grab_by_force(data, target->owner_id, candidate_id, ticks, user, grabbed, result, error);
}

static gboolean
manual_block(
	gpointer                   data,
	const AxisWebManualTarget *target,
	gint64                     candidate_id,
	const gchar               *user,
	GError                   **error
){
	return axis_music_block_candidate(data, target->owner_id, candidate_id, user, error);
}

static AxisWebManualInfo manual_info = {
	"/music/albums",
	"album",
	manual_levels,
	manual_hold,
	manual_release,
	manual_status,
	manual_read,
	manual_search,
	manual_preview,
	manual_grab,
	manual_force_preview,
	manual_force_grab,
	manual_block,
	AXIS_MUSIC_MODULE_ID,
	NULL,	/* own: the format profile's words, set at registration */
	manual_more
};

/* ── Needs attention ────────────────────────────────────────────── */

/*
 * MusicBrainz's answers that could not be read, three in a row with none
 * between that could: one notice, which names MusicBrainz and links to
 * Music settings, where its card says it too.  In memory only.
 */
static gboolean
unreadable_source(
	const AxisAttentionReading  *reading,
	GPtrArray                   *items,
	gpointer                     user_data,
	GError                     **error
){
	AxisMusic *self = user_data;
	const AxisMetaProviderInfo *info = axis_music_provider(self);
	AxisMetaProviderStatus status;
	AxisAttentionItem *item;

	if (info == NULL || !music_status(self, &status))
		return TRUE;
	if (status.unreadable_us != 0 && status.unreadable_runs >= UNREADABLE_NOTICE_RUNS) {
		g_autofree gchar *why = axis_library_text_clean(status.unreadable_why != NULL ? status.unreadable_why :
			"it was not of the shape that Axis reads", UNREADABLE_NOTICE_CHARS);
		g_autofree gchar *text = g_strdup_printf("MusicBrainz's answers cannot be read: %s. The details stored "
			"before are shown; a newer version of Axis may be needed.", why);

		item = axis_attention_item_new("music.unreadable", info->name, AXIS_ATTENTION_LOOK, 1,
			status.unreadable_us / G_USEC_PER_SEC);
		axis_attention_item_say(item, text, NULL, NULL);
		axis_attention_item_link(item, "/music/settings#musicbrainz", "Open Music settings");
		item->since_us = status.unreadable_us;
		g_ptr_array_add(items, item);
	}
	axis_meta_provider_status_clear(&status);
	(void)reading;
	return TRUE;
}

/* ── The dashboard ──────────────────────────────────────────────── */

typedef struct
{
	gboolean ok;
	guint    counts[AXIS_ALBUM_N_STATES];
	gint64   taken_us;
} DashFigures;

static gpointer
dash_collect(gpointer user_data)
{
	AxisMusic *self = user_data;
	DashFigures *figures = g_new0(DashFigures, 1);
	g_autoptr(GError) error = NULL;

	figures->taken_us = g_get_real_time();
	figures->ok = axis_music_count(self, figures->counts, &error);
	if (!figures->ok)
		g_debug("dashboard: the albums could not be counted: %s", error->message);
	return figures;
}

/* "Music", and the albums in each state that has any, each linking to the
 * list of that state, in the card of what is coming in, after Books. */
static void
dash_render(
	AxisWebDashboard *board,
	HtmxRequest      *request,
	gpointer          data,
	gpointer          user_data
){
	DashFigures *figures = data;
	HtmxDiv *piece;
	HtmxUl *list;
	guint total = 0;
	guint i;

	if (figures == NULL || !figures->ok)
		return;
	for (i = 0; i < AXIS_ALBUM_N_STATES; i++)
		total += figures->counts[i];
	if (total == 0)
		return;
	piece = htmx_div_new();
	htmx_element_add_class(HTMX_ELEMENT(piece), "dash-piece");
	ADD(piece, text_node(HTMX_NODE(htmx_p_new()), "dash-subhead", "Music"));
	list = htmx_ul_new();
	htmx_element_add_class(HTMX_ELEMENT(list), "space-list");
	for (i = 0; i < AXIS_ALBUM_N_STATES; i++) {
		g_autofree gchar *href = NULL;
		g_autofree gchar *count = NULL;
		HtmxLi *item;
		HtmxSpan *name;
		HtmxA *link;

		if (figures->counts[i] == 0)
			continue;
		href = g_strdup_printf("/music?state=%s", axis_album_state_name(i));
		count = g_strdup_printf("%u", figures->counts[i]);
		item = htmx_li_new();
		name = htmx_span_new();
		link = htmx_a_new_with_href(href);
		htmx_element_add_class(HTMX_ELEMENT(item), "space-item");
		htmx_element_add_class(HTMX_ELEMENT(name), "space-name");
		htmx_node_set_text_content(HTMX_NODE(link), axis_album_state_label(i));
		ADD(name, link);
		ADD(item, name);
		ADD(item, text_node(HTMX_NODE(htmx_span_new()), "space-figures", count));
		ADD(list, item);
	}
	ADD(piece, list);
	ADD(piece, axis_web_dashboard_as_of("As of", figures->taken_us));
	axis_web_dashboard_add(board, AXIS_WEB_DASHBOARD_COMING_IN, 35, "/music", HTMX_NODE(piece));
	(void)request;
	(void)user_data;
}

/* The albums that need attention, at most. */
#define ATTENTION_ALBUMS 100

/*
 * The albums that need a person, for "Needs attention" (stage 1b): one
 * notice for each album and each reason, "Waiting for you", naming it and
 * linking to its page, where Search by hand and Album settings are (never to
 * the Music list); no notice for a grab.  The reasons are the states the
 * album's page calls Needs attention (axis_album_derive()): the release
 * chosen for it gone from MusicBrainz or another album's now
 * (music.chosen_release), and %AXIS_MUSIC_SEARCHES_BEFORE_ATTENTION
 * automatic searches in a row without an acceptable release
 * (music.unfound).  The second does not read whether a search is queued or
 * running: its weekly search leaves the notice standing, so that it is told
 * once, not again at each search.  Its "newest" is the album's latest
 * 'attention' event, so that needing attention again later (after another
 * profile started the count over) is a new occurrence.  One statement over
 * the albums.
 */
/* (Stage 1c.)  An album whose download's import waits for a person: one
 * notice for it, naming it and linking to its question (#hold).  The
 * shared notice of blocked imports leaves music's out (web/axis-web-
 * imports.c), so that one wait is one notice.  Its number is the import's,
 * so that a second question of the same album is shown again once the
 * first was dismissed. */
static gboolean
held_items(
	AxisMusic                   *self,
	const AxisAttentionReading  *reading,
	GPtrArray                   *items,
	GError                     **error
){
	g_autoptr(AxisDbResult) result = NULL;
	guint i;

	if (!axis_db_pool_query_bounded(self->pool, "SELECT a.id, t.title,"
	        " (SELECT string_agg(coalesce(c.credited, ar.name) || coalesce(c.join_phrase, ''), '' ORDER BY c.position)"
	        "   FROM meta_music_credit c JOIN meta_music_artist ar ON ar.id = c.artist_id WHERE c.title_id = t.id),"
	        " i.id, i.reason, coalesce((extract(epoch FROM i.updated_at) * 1000000)::bigint, 0)"
	        " FROM music_album a JOIN meta_title t ON t.id = a.title_id"
	        " JOIN music_grab g ON g.album_id = a.id AND g.closed_at IS NULL AND g.completed_at IS NOT NULL"
	        " JOIN LATERAL (SELECT x.id, x.state, x.reason, x.updated_at FROM import x WHERE x.download_id = g.download_id"
	        "  ORDER BY x.id DESC LIMIT 1) i ON i.state = 'blocked'"
	        " ORDER BY a.id LIMIT " G_STRINGIFY(ATTENTION_ALBUMS), reading->deadline_ms, &result, error))
		return FALSE;
	for (i = 0; i < axis_db_result_get_n_rows(result); i++) {
		const gchar *title = axis_db_result_get_text(result, i, 1);
		const gchar *artist = axis_db_result_get_text(result, i, 2);
		g_autofree gchar *name = artist != NULL ? g_strdup_printf("%s by %s", title, artist) : g_strdup(title);
		g_autofree gchar *subject = NULL;
		g_autofree gchar *href = NULL;
		AxisAttentionItem *item;
		gint64 album = 0;
		gint64 import = 0;
		gint64 since = 0;

		axis_db_result_get_int64(result, i, 0, &album);
		axis_db_result_get_int64(result, i, 3, &import);
		axis_db_result_get_int64(result, i, 5, &since);
		subject = g_strdup_printf("%" G_GINT64_FORMAT, album);
		href = g_strdup_printf("/music/albums/%" G_GINT64_FORMAT "#hold", album);
		item = axis_attention_item_new("music.held", subject, AXIS_ATTENTION_WAITING, 1, import);
		axis_attention_item_say(item, "The album ", name,
			g_str_has_prefix(axis_db_result_get_text(result, i, 4), "music_folder_") &&
			axis_music_hold_answerable(axis_db_result_get_text(result, i, 4)) ? " waits for you: your library already "
			"has songs of it that Axis did not file. Say where to file the download's songs, or refuse the download." :
			g_strcmp0(axis_db_result_get_text(result, i, 4), "music_folder_has") == 0 ? " waits for you: your folders "
			"have, or may have, every song its download brings that it lacks. Open the album to see which, or refuse "
			"the download." :
			g_strcmp0(axis_db_result_get_text(result, i, 4), "music_folder_unread") == 0 ? " waits for you: a folder "
			"of yours for it holds songs Axis has not read, cannot be read, or is not as Axis last saw it. Open the "
			"album to see which, and retry its import once that is put right." :
			axis_music_hold_answerable(axis_db_result_get_text(result, i, 4)) ? " waits for you: its download brings "
			"part of what it lacks, or fits it only in part. File its songs, or refuse the download." :
			" waits for you: its download cannot be filed as it is. Open the album to see why, and retry its import "
			"once that is put right.");
		axis_attention_item_link(item, href, "Open the album");
		item->since_us = since;
		g_ptr_array_add(items, item);
	}
	return TRUE;
}

/* (Stage 1c's tags.)  An album whose last import filed songs, every one of
 * them without tags for a reason other than its format (no song's tags
 * could be written and proven): one notice, "Worth a look", naming it and
 * linking to its page, where the line "Filed without tags:" says why.  One
 * song filed without tags is that line alone, and so is an album of a
 * format Axis does not write (AXIS_MUSIC_TAG_NOT_WRITTEN), about which
 * nothing can be done yet.  Its number is the import's, so that the next
 * import's is told again. */
static gboolean
untagged_items(
	AxisMusic                   *self,
	const AxisAttentionReading  *reading,
	GPtrArray                   *items,
	GError                     **error
){
	g_autoptr(AxisDbResult) result = NULL;
	guint i;

	if (!axis_db_pool_query_bounded(self->pool, "SELECT a.id, t.title,"
	        " (SELECT string_agg(coalesce(c.credited, ar.name) || coalesce(c.join_phrase, ''), '' ORDER BY c.position)"
	        "   FROM meta_music_credit c JOIN meta_music_artist ar ON ar.id = c.artist_id WHERE c.title_id = t.id),"
	        " x.import_id, x.note, coalesce((extract(epoch FROM x.at) * 1000000)::bigint, 0)"
	        " FROM music_album a JOIN meta_title t ON t.id = a.title_id"
	        " JOIN LATERAL (SELECT f.import_id, count(*) AS n, count(*) FILTER (WHERE f.tags = 'own'"
	        "  AND f.tags_note IS NOT NULL AND f.tags_note <> '" AXIS_MUSIC_TAG_NOT_WRITTEN "') AS failed,"
	        " min(f.tags_note) AS note, max(f.filed_at) AS at"
	        "  FROM music_file f WHERE f.album_id = a.id AND f.import_id IS NOT NULL GROUP BY f.import_id"
	        "  ORDER BY f.import_id DESC LIMIT 1) x ON x.n = x.failed"
	        " ORDER BY a.id LIMIT " G_STRINGIFY(ATTENTION_ALBUMS), reading->deadline_ms, &result, error))
		return FALSE;
	for (i = 0; i < axis_db_result_get_n_rows(result); i++) {
		const gchar *title = axis_db_result_get_text(result, i, 1);
		const gchar *artist = axis_db_result_get_text(result, i, 2);
		g_autofree gchar *name = artist != NULL ? g_strdup_printf("%s by %s", title, artist) : g_strdup(title);
		g_autofree gchar *subject = NULL;
		g_autofree gchar *href = NULL;
		g_autofree gchar *tail = NULL;
		AxisAttentionItem *item;
		gint64 album = 0;
		gint64 import = 0;
		gint64 since = 0;

		axis_db_result_get_int64(result, i, 0, &album);
		axis_db_result_get_int64(result, i, 3, &import);
		axis_db_result_get_int64(result, i, 5, &since);
		subject = g_strdup_printf("%" G_GINT64_FORMAT, album);
		href = g_strdup_printf("/music/albums/%" G_GINT64_FORMAT, album);
		tail = g_strdup_printf(" was filed without tags: its songs are in the library as they came, because %s.",
			axis_db_result_get_text(result, i, 4));
		item = axis_attention_item_new("music.untagged", subject, AXIS_ATTENTION_LOOK, 1, import);
		axis_attention_item_say(item, "The album ", name, tail);
		axis_attention_item_link(item, href, "Open the album");
		item->since_us = since;
		g_ptr_array_add(items, item);
	}
	return TRUE;
}

static gboolean
albums_source(
	const AxisAttentionReading  *reading,
	GPtrArray                   *items,
	gpointer                     user_data,
	GError                     **error
){
	AxisMusic *self = user_data;
	g_autoptr(AxisDbResult) result = NULL;
	g_autofree gchar *limit = g_strdup_printf("%d", AXIS_MUSIC_SEARCHES_BEFORE_ATTENTION);
	g_autofree gchar *sql = NULL;
	guint i;

	/* Off, the album's page answers 404: no notice links there. */
	if (self->pool == NULL || axis_music_provider(self) == NULL)
		return TRUE;
	sql = g_strdup_printf("SELECT a.id, t.title,"
		" (SELECT string_agg(coalesce(c.credited, ar.name) || coalesce(c.join_phrase, ''), '' ORDER BY c.position)"
		"   FROM meta_music_credit c JOIN meta_music_artist ar ON ar.id = c.artist_id WHERE c.title_id = t.id),"
		" coalesce(cr.gone OR cr.title_id <> a.title_id, false), coalesce(cr.title_id <> a.title_id, false),"
		" coalesce(a.chosen_release_id, 0),"
		" a.searches_unfound >= %s AND a.root_id IS NOT NULL AND NOT coalesce(t.release_date > current_date, false),"
		" coalesce(e.id, 0), coalesce((extract(epoch FROM e.created_at) * 1000000)::bigint, 0)"
		" FROM music_album a JOIN meta_title t ON t.id = a.title_id"
		" LEFT JOIN meta_music_release cr ON cr.id = a.chosen_release_id"
		" LEFT JOIN LATERAL (SELECT x.id, x.created_at FROM music_event x WHERE x.album_id = a.id"
		"  AND x.kind = 'attention' ORDER BY x.id DESC LIMIT 1) e ON true"
		" WHERE a.get_missing AND NOT EXISTS (SELECT 1 FROM music_grab g WHERE g.album_id = a.id AND g.closed_at IS NULL)"
		"  AND (coalesce(cr.gone OR cr.title_id <> a.title_id, false) OR (a.searches_unfound >= %s"
		"   AND a.root_id IS NOT NULL AND NOT coalesce(t.release_date > current_date, false)))"
		" ORDER BY a.id LIMIT " G_STRINGIFY(ATTENTION_ALBUMS), limit, limit);
	if (!axis_db_pool_query_bounded(self->pool, sql, reading->deadline_ms, &result, error))
		return FALSE;
	for (i = 0; i < axis_db_result_get_n_rows(result); i++) {
		const gchar *title = axis_db_result_get_text(result, i, 1);
		const gchar *artist = axis_db_result_get_text(result, i, 2);
		g_autofree gchar *name = artist != NULL ? g_strdup_printf("%s by %s", title, artist) : g_strdup(title);
		g_autofree gchar *subject = NULL;
		g_autofree gchar *href = NULL;
		gboolean gone = FALSE;
		gboolean elsewhere = FALSE;
		gboolean unfound = FALSE;
		gint64 album = 0;
		gint64 chosen = 0;
		gint64 event = 0;
		gint64 since = 0;

		axis_db_result_get_int64(result, i, 0, &album);
		axis_db_result_get_boolean(result, i, 3, &gone);
		axis_db_result_get_boolean(result, i, 4, &elsewhere);
		axis_db_result_get_int64(result, i, 5, &chosen);
		axis_db_result_get_boolean(result, i, 6, &unfound);
		axis_db_result_get_int64(result, i, 7, &event);
		axis_db_result_get_int64(result, i, 8, &since);
		subject = g_strdup_printf("%" G_GINT64_FORMAT, album);
		href = g_strdup_printf("/music/albums/%" G_GINT64_FORMAT, album);
		/* As the album's page puts it: the chosen release first. */
		if (gone) {
			AxisAttentionItem *item = axis_attention_item_new("music.chosen_release", subject, AXIS_ATTENTION_WAITING,
				1, chosen);

			axis_attention_item_say(item, "The album ", name, elsewhere ? " needs attention: MusicBrainz lists the "
				"release chosen for it under another album now. Choose another release, or count its songs against "
				"the reference release." : " needs attention: MusicBrainz no longer lists the release chosen for it. "
				"Choose another release, or count its songs against the reference release.");
			axis_attention_item_link(item, href, "Open the album");
			g_ptr_array_add(items, item);
		} else if (unfound) {
			g_autofree gchar *tail = g_strdup_printf(" needs attention: it was searched %d times in a row without an "
				"acceptable release. Search by hand lists what the indexers have, with why each was refused; another "
				"format profile may take one. Axis searches for it once a week meanwhile.",
				AXIS_MUSIC_SEARCHES_BEFORE_ATTENTION);
			AxisAttentionItem *item = axis_attention_item_new("music.unfound", subject, AXIS_ATTENTION_WAITING, 1,
				event);

			axis_attention_item_say(item, "The album ", name, tail);
			axis_attention_item_link(item, href, "Open the album");
			item->since_us = since;
			g_ptr_array_add(items, item);
		}
	}
	return held_items(self, reading, items, error) && untagged_items(self, reading, items, error);
}

/* A follow whose reads failed three times in a row (stage 5): one notice
 * for the artist, linking to its page, where the follow and its last
 * failure are. */
static gboolean
follows_source(
	const AxisAttentionReading  *reading,
	GPtrArray                   *items,
	gpointer                     user_data,
	GError                     **error
){
	AxisMusic *self = user_data;
	g_autoptr(AxisDbResult) result = NULL;
	guint i;

	/* Off, the artist's page answers 404: no notice links there. */
	if (self->pool == NULL || axis_music_provider(self) == NULL)
		return TRUE;
	/* It began with the first of the failures in a row: newest stays while
	 * they go on, so a dismissed notice stays dismissed, and comes back
	 * only after a read worked and failed again. */
	if (!axis_db_pool_query_bounded(self->pool, "SELECT f.id, f.artist_id, ar.name, f.failures, f.failed_why,"
	        " coalesce(floor(extract(epoch FROM f.failing_since) * 1000000), 0)::bigint,"
	        " coalesce(floor(extract(epoch FROM f.failing_since)), 0)::bigint"
	        " FROM music_follow f JOIN meta_music_artist ar ON ar.id = f.artist_id"
	        " WHERE f.failures >= " G_STRINGIFY(AXIS_MUSIC_FOLLOW_NOTICE_AFTER)
	        " ORDER BY f.id LIMIT " G_STRINGIFY(ATTENTION_ALBUMS), reading->deadline_ms, &result, error))
		return FALSE;
	for (i = 0; i < axis_db_result_get_n_rows(result); i++) {
		g_autofree gchar *subject = NULL;
		g_autofree gchar *href = NULL;
		g_autofree gchar *tail = NULL;
		const gchar *why = axis_db_result_get_text(result, i, 4);
		AxisAttentionItem *item;
		gint64 follow = 0;
		gint64 artist = 0;
		gint64 failures = 0;
		gint64 since = 0;
		gint64 newest = 0;

		axis_db_result_get_int64(result, i, 0, &follow);
		axis_db_result_get_int64(result, i, 1, &artist);
		axis_db_result_get_int64(result, i, 3, &failures);
		axis_db_result_get_int64(result, i, 5, &since);
		axis_db_result_get_int64(result, i, 6, &newest);
		subject = g_strdup_printf("%" G_GINT64_FORMAT, follow);
		href = g_strdup_printf("/music/artists/%" G_GINT64_FORMAT "#follow", artist);
		tail = g_strdup_printf(" could not be read at MusicBrainz %" G_GINT64_FORMAT " times in a row, so Axis adds "
			"no new album of it: %s", failures, why != NULL ? why : "it did not answer.");
		item = axis_attention_item_new("music.follow", subject, AXIS_ATTENTION_LOOK, 1, newest);
		axis_attention_item_say(item, "The followed artist ", axis_db_result_get_text(result, i, 2), tail);
		axis_attention_item_link(item, href, "Open the artist");
		item->since_us = since;
		g_ptr_array_add(items, item);
	}
	return TRUE;
}

/* ── An album's card and title page elsewhere ───────────────────── */

/* The albums of the titles shown: title id -> AxisAlbumFacts. */
static gpointer
actions_collect(
	const GPtrArray    *titles,
	AxisWebActionPlace  place,
	gpointer            user_data
){
	AxisMusic *self = user_data;
	g_autoptr(GArray) ids = g_array_new(FALSE, FALSE, sizeof(gint64));
	g_autoptr(GError) error = NULL;
	GHashTable *albums = NULL;
	guint i;

	if (place != AXIS_WEB_ACTION_CARD && place != AXIS_WEB_ACTION_PAGE)
		return NULL;
	for (i = 0; titles != NULL && i < titles->len; i++) {
		const AxisMetaTitle *title = g_ptr_array_index(titles, i);

		if (title->kind == AXIS_META_KIND_ALBUM && title->id > 0)
			g_array_append_val(ids, title->id);
	}
	if (ids->len == 0)
		return NULL;
	if (!axis_music_find_titles(self, ids, &albums, &error)) {
		g_debug("music: the cards' albums could not be read: %s", error->message);
		return NULL;
	}
	return albums;
}

/* Whether the person has it: every song of it or some, whatever Axis is
 * doing about the others. */
static gboolean
album_had(const AxisAlbumFacts *album)
{
	return album->songs > 0;
}

/* The state of an album that Axis manages: a label on a card, which opens
 * the album's page, and on the title page beside the button that does. */
static HtmxNode *
actions_render(
	HtmxRequest         *request,
	AxisWebActionPlace   place,
	const AxisMetaTitle *title,
	gpointer             figures,
	gpointer             user_data
){
	const AxisAlbumFacts *album;
	g_autofree gchar *css = NULL;
	g_autofree gchar *page = NULL;
	AxisAlbumState state;
	HtmxNode *mark;

	if (figures == NULL || title->kind != AXIS_META_KIND_ALBUM ||
	    (place != AXIS_WEB_ACTION_CARD && place != AXIS_WEB_ACTION_PAGE) ||
	    (album = g_hash_table_lookup(figures, &title->id)) == NULL)
		return NULL;
	state = axis_album_derive(album, NULL);
	css = g_strdup_printf("film-mark-%s", axis_album_state_name(state));
	mark = text_node(HTMX_NODE(htmx_span_new()), "film-mark", axis_album_state_label(state));
	htmx_element_add_class(HTMX_ELEMENT(mark), css);
	if (place == AXIS_WEB_ACTION_CARD)
		return mark;
	page = album_href(album->id);
	return axis_web_library_piece_new(request, mark, page, album_had(album), "Music");
}

static gboolean
actions_library(
	const AxisMetaTitle  *title,
	gpointer              figures,
	gchar               **page,
	gpointer              user_data
){
	const AxisAlbumFacts *album = figures != NULL && title->kind == AXIS_META_KIND_ALBUM ?
		g_hash_table_lookup(figures, &title->id) : NULL;

	if (album == NULL)
		return FALSE;
	*page = album_href(album->id);
	return album_had(album);
}

/* The search "In your library only". */
static gboolean
find_held(
	const gchar  *words,
	guint         most,
	GArray      **ids,
	gpointer      user_data,
	GError      **error
){
	return axis_music_find_held(user_data, words, most, ids, error);
}

static void
actions_free(gpointer figures)
{
	if (figures != NULL)
		g_hash_table_unref(figures);
}

/* ── The routes ─────────────────────────────────────────────────── */

void
axis_music_web_register(
	AxisMusic *self,
	AxisWeb   *web
){
	axis_web_add_title_actions_full(web, actions_collect, actions_render, actions_library, actions_free, self);
	axis_web_add_title_finder(web, AXIS_META_KIND_ALBUM, find_held, self);
	axis_web_add_attention_source(web, "the music provider's answers", unreadable_source, self);
	axis_web_add_attention_source(web, "the albums", albums_source, self);
	axis_web_add_attention_source(web, "the followed artists", follows_source, self);
	axis_web_add_dashboard_part(web, dash_collect, dash_render, g_free, self);
	/* The fixed addresses before the ones with a parameter in their place. */
	axis_web_route_full(web, HTMX_METHOD_GET, "/music", AXIS_WEB_ROUTE_DEFAULT, handle_list, self);
	axis_web_route_full(web, HTMX_METHOD_GET, "/music/wanted", AXIS_WEB_ROUTE_DEFAULT, handle_wanted, self);
	axis_web_route_full(web, HTMX_METHOD_GET, "/music/artists", AXIS_WEB_ROUTE_DEFAULT, handle_artists, self);
	axis_web_route_full(web, HTMX_METHOD_GET, "/music/history", AXIS_WEB_ROUTE_DEFAULT, handle_history, self);
	axis_web_route_full(web, HTMX_METHOD_GET, "/music/add", AXIS_WEB_ROUTE_ADMIN, handle_add_page, self);
	axis_web_route_full(web, HTMX_METHOD_GET, "/music/add/results", AXIS_WEB_ROUTE_ADMIN, handle_add_results, self);
	axis_web_route_full(web, HTMX_METHOD_GET, "/music/profiles", AXIS_WEB_ROUTE_ADMIN, handle_profiles, self);
	axis_web_route_full(web, HTMX_METHOD_POST, "/music/profiles/:id", AXIS_WEB_ROUTE_ADMIN, handle_profile_save,
		self);
	axis_web_route_full(web, HTMX_METHOD_GET, "/music/settings", AXIS_WEB_ROUTE_ADMIN, handle_settings, self);
	axis_web_route_full(web, HTMX_METHOD_POST, "/music/settings", AXIS_WEB_ROUTE_ADMIN, handle_settings_save, self);
	axis_web_route_full(web, HTMX_METHOD_POST, "/music/albums", AXIS_WEB_ROUTE_ADMIN, handle_add, self);
	axis_web_route_full(web, HTMX_METHOD_GET, "/music/albums/:id", AXIS_WEB_ROUTE_DEFAULT, handle_album, self);
	axis_web_route_full(web, HTMX_METHOD_GET, "/music/albums/:id/file-held", AXIS_WEB_ROUTE_ADMIN,
		handle_file_held_page, self);
	axis_web_route_full(web, HTMX_METHOD_POST, "/music/albums/:id/file-held", AXIS_WEB_ROUTE_ADMIN, handle_file_held,
		self);
	axis_web_route_full(web, HTMX_METHOD_POST, "/music/albums/:id/retry-held", AXIS_WEB_ROUTE_ADMIN,
		handle_retry_held, self);
	axis_web_route_full(web, HTMX_METHOD_GET, "/music/albums/:id/remove", AXIS_WEB_ROUTE_ADMIN, handle_remove_page,
		self);
	axis_web_route_full(web, HTMX_METHOD_POST, "/music/albums/:id/edit", AXIS_WEB_ROUTE_ADMIN, handle_edit, self);
	axis_web_route_full(web, HTMX_METHOD_POST, "/music/albums/:id/switch", AXIS_WEB_ROUTE_ADMIN, handle_switch, self);
	axis_web_route_full(web, HTMX_METHOD_POST, "/music/albums/:id/release", AXIS_WEB_ROUTE_ADMIN, handle_release,
		self);
	axis_web_route_full(web, HTMX_METHOD_POST, "/music/albums/:id/remove", AXIS_WEB_ROUTE_ADMIN, handle_remove, self);
	axis_web_route_full(web, HTMX_METHOD_GET, "/music/albums/:id/fetching", AXIS_WEB_ROUTE_DEFAULT,
		handle_album_fetching, self);
	axis_web_route_full(web, HTMX_METHOD_POST, "/music/albums/:id/fetch", AXIS_WEB_ROUTE_ADMIN, handle_album_fetch,
		self);
	axis_web_route_full(web, HTMX_METHOD_GET, "/music/artists/:id", AXIS_WEB_ROUTE_DEFAULT, handle_artist, self);
	axis_web_route_full(web, HTMX_METHOD_GET, "/music/artists/:id/fetching", AXIS_WEB_ROUTE_ADMIN,
		handle_artist_fetching, self);
	axis_web_route_full(web, HTMX_METHOD_POST, "/music/artists/:id/ticks", AXIS_WEB_ROUTE_ADMIN, handle_artist_ticks,
		self);
	axis_web_route_full(web, HTMX_METHOD_POST, "/music/artists/:id/add", AXIS_WEB_ROUTE_ADMIN, handle_add_many,
		self);
	axis_web_route_full(web, HTMX_METHOD_POST, "/music/artists/:id/fetch", AXIS_WEB_ROUTE_ADMIN, handle_artist_fetch,
		self);
	axis_web_route_full(web, HTMX_METHOD_GET, "/music/artists/:id/follow", AXIS_WEB_ROUTE_ADMIN, handle_follow_form,
		self);
	axis_web_route_full(web, HTMX_METHOD_POST, "/music/artists/:id/follow", AXIS_WEB_ROUTE_ADMIN, handle_follow, self);
	axis_web_route_full(web, HTMX_METHOD_GET, "/music/artists/:id/stop", AXIS_WEB_ROUTE_ADMIN, handle_stop_page, self);
	axis_web_route_full(web, HTMX_METHOD_GET, "/music/artists/:id/stop-and-remove", AXIS_WEB_ROUTE_ADMIN,
		handle_stop_remove_page, self);
	axis_web_route_full(web, HTMX_METHOD_POST, "/music/artists/:id/stop", AXIS_WEB_ROUTE_ADMIN, handle_stop, self);
	axis_web_route_full(web, HTMX_METHOD_POST, "/music/albums/:id/search", AXIS_WEB_ROUTE_ADMIN, handle_search, self);
	axis_web_route_full(web, HTMX_METHOD_POST, "/music/albums/:id/blocklist/:entry/remove", AXIS_WEB_ROUTE_ADMIN,
		handle_unblock, self);
	/* Music on disk and Missing songs (stage 4). */
	axis_music_web_disk_register(self, web);
	axis_music_web_disk_confirm_register(self, web);
	axis_music_web_import_folder_register(self, web);
	axis_music_duplicates_register(self, web);
	axis_music_web_fix_register(self, web);
	axis_music_web_tags_register(self, web);
	axis_music_web_tags_album_register(self, web);
	axis_music_web_tags_choose_register(self, web);
	axis_music_web_tags_batch_register(self, web);
	axis_music_web_tags_write_register(self, web);
	axis_music_web_tags_run_register(self, web);
	axis_music_web_tags_undo_register(self, web);
	axis_music_web_tags_go_on_register(self, web);
	axis_music_web_tags_kept_register(self, web);
	axis_music_web_move_register(self, web);
	axis_music_remove_register(self, web);
	axis_music_web_replace_register(self, web);
	axis_music_web_soulseek_register(self, web);
	/* Search by hand, its grab by hand and by force
	 * (/music/albums/:id/manual/...). */
	manual_info.own = axis_music_judge_info();
	axis_web_manual_register(web, &manual_info, self);
	/* A song's player and the list for another player (stage 2). */
	axis_music_player_register(self, web);
}
