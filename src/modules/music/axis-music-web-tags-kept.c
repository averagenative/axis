/*
 * axis-music-web-tags-kept.c - Tag plans: the originals that Fix tags keeps
 * without an end, and the page on which a person lets them go
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 *   GET  /music/tags/kept          the albums whose originals Axis keeps, and
 *                                  why
 *   GET  /music/tags/kept/let-go   what letting go does: of the album album=,
 *                                  or of every one that the page shows
 *   POST /music/tags/kept/let-go   the yes (digest=, album=)
 *
 * (add-music-module, stage 6, task 8.8; design.md section 13.)  The words and
 * the presses; axis-music-fix-kept.c decides, under its locks, whether what a
 * person confirmed is still what the page showed.  Everything here is an
 * administrator's.
 */

#include "modules/music/axis-music-fix-private.h"

#include "web/axis-web-action-row.h"
#include "web/axis-web-auth-private.h"
#include "web/axis-web-browser-private.h"
#include "web/axis-web-place.h"
#include "web/axis-web-private.h"
#include "web/axis-web-storage-private.h"

#define ADD    axis_web_storage_add
#define ID     G_GINT64_FORMAT
#define LET_GO AXIS_MUSIC_WEB_KEPT_PAGE "/let-go"

typedef struct
{
	gint64            album;	/* 0: every one that the page shows */
	gboolean          ask;	/* the page that asks, or its yes */
	gchar            *digest;	/* the yes */
	gchar            *user;
	AxisMusicFixKept  kept;
	GError           *error;
} KeptWork;

static void
kept_work_free(gpointer data)
{
	KeptWork *work = data;

	g_free(work->digest);
	g_free(work->user);
	axis_music_fix_kept_clear(&work->kept);
	g_clear_error(&work->error);
	g_free(work);
}

static void
kept_run(
	AxisMusic *self,
	gpointer   data
){
	KeptWork *work = data;

	if (work->digest != NULL)
		(void)axis_music_fix_kept_end(self, work->album, work->digest, work->user, &work->kept, &work->error);
	else
		(void)axis_music_fix_kept_load(self, work->album, &work->kept, &work->error);
}

/* "3 original files, 20 MB". */
static gchar *
amount(
	guint   files,
	guint64 bytes
){
	g_autofree gchar *counted = axis_music_web_tags_counted(files, "original file", "original files");
	g_autofree gchar *size = axis_web_browser_format_size(bytes);

	return g_strdup_printf("%s, %s", counted, size);
}

static const gchar *
title_of(const AxisMusicFixKeptAlbum *album)
{
	return album->title != NULL ? album->title : "An album that is no longer in Axis";
}

HtmxNode *
axis_music_web_kept_card(const AxisMusicFixKept *kept)
{
	HtmxNode *card;
	AxisWebActionRow *row;
	g_autofree gchar *albums = NULL;
	g_autofree gchar *all = NULL;
	g_autofree gchar *said = NULL;

	if (kept->albums == NULL || kept->albums->len == 0)
		return NULL;
	card = axis_web_storage_card("Originals that Axis keeps");
	htmx_element_add_class(HTMX_ELEMENT(card), "tag-run");
	htmx_element_set_id(HTMX_ELEMENT(card), "kept");
	albums = axis_music_web_tags_counted((gint64)kept->albums->len + kept->more, "album", "albums");
	all = amount(kept->files, kept->bytes);
	said = g_strdup_printf("Axis keeps originals of %s%s%s. You can see why and where they are, and let them go.", albums,
		kept->more == 0 ? ": " : "", kept->more == 0 ? all : "");
	ADD(card, axis_web_storage_text(NULL, said));
	row = axis_web_action_row_new(NULL);
	axis_web_action_row_link(row, AXIS_WEB_ACTION_PLAIN, AXIS_MUSIC_WEB_KEPT_PAGE, "See these originals");
	ADD(card, axis_web_action_row_end(row));
	return card;
}

/* What becomes of the originals of @album when nobody lets them go. */
static gchar *
what_comes(const AxisMusicFixKeptAlbum *album)
{
	g_autofree gchar *at = NULL;

	if (album->stays)
		return g_strdup("Axis does not delete these originals by itself.");
	if (album->looks)
		return g_strdup("Their time is over. Axis reads the songs again each day, and deletes these originals when every song is as "
			"it should be.");
	if (album->until <= g_get_real_time() / G_USEC_PER_SEC)
		return g_strdup("Their time is over. Once Axis can write to their disk, it reads the songs, and deletes these originals when "
			"every song is as it should be.");
	at = axis_web_format_time(album->until * G_USEC_PER_SEC, "");
	return g_strdup_printf("Their time is over at %s. Axis then reads the songs, and deletes these originals when every song is as it "
		"should be.", at);
}

/* The card of one album: whose they are, where, how many, and why. */
static HtmxNode *
album_card(
	const AxisMusicFixKeptAlbum *album,
	gboolean                     acts
){
	HtmxNode *card = axis_web_storage_card(title_of(album));
	HtmxDetails *details = htmx_details_new();
	HtmxSummary *head = htmx_summary_new();
	HtmxUl *list = album->says->len > 0 ? htmx_ul_new() : NULL;
	HtmxUl *places = htmx_ul_new();
	g_autofree gchar *all = amount(album->files, album->bytes);
	g_autoptr(GString) said = g_string_new(all);
	guint i;

	htmx_element_add_class(HTMX_ELEMENT(card), "tag-run");
	for (i = 0; i < album->where->len; i++)
		g_string_append_printf(said, "%s%s", i == 0 ? ", of " : "; ", (const gchar *)g_ptr_array_index(album->where, i));
	g_string_append(said, album->there ? "." : ". The album was removed from Axis.");
	ADD(card, axis_web_storage_text(NULL, said->str));
	for (i = 0; i < album->says->len; i++) {
		HtmxLi *item = htmx_li_new();

		ADD(item, axis_music_web_tags_words(g_ptr_array_index(album->says, i)));
		ADD(list, item);
	}
	if (list != NULL)
		ADD(card, list);
	htmx_element_add_class(HTMX_ELEMENT(details), "tag-names");
	htmx_node_set_text_content(HTMX_NODE(head), "Show where the files are");
	for (i = 0; i < album->places->len; i++)
		ADD(places, htmx_li_new_with_text(g_ptr_array_index(album->places, i)));
	ADD(details, head);
	ADD(details, places);
	ADD(card, details);
	if (acts) {
		g_autofree gchar *comes = what_comes(album);
		AxisWebActionRow *row = axis_web_action_row_new(NULL);
		g_autofree gchar *open = g_strdup_printf("/music/tags/albums/%" ID, album->album);
		g_autofree gchar *go = g_strdup_printf(LET_GO "?album=%" ID, album->album);

		ADD(card, axis_web_storage_text(NULL, comes));
		if (album->there)
			axis_web_action_row_link(row, AXIS_WEB_ACTION_PLAIN, open, "Open the album's tags");
		axis_web_action_row_link(row, AXIS_WEB_ACTION_DANGER, go, "Let these originals go");
		ADD(card, axis_web_action_row_end(row));
	}
	return card;
}

static HtmxNode *
list_page(const KeptWork *work)
{
	HtmxNode *content = HTMX_NODE(htmx_div_new());
	guint i;

	if (work->kept.albums->len == 0) {
		ADD(content, axis_web_storage_text("no-results", "Axis keeps no original without an end now."));
		return content;
	}
	for (i = 0; i < work->kept.albums->len; i++)
		ADD(content, album_card(g_ptr_array_index(work->kept.albums, i), TRUE));
	if (work->kept.more > 0) {
		g_autofree gchar *more = axis_music_web_tags_counted(work->kept.more, "other album is", "other albums are");
		g_autofree gchar *said = g_strdup_printf("%s not shown. They come when these are decided.", more);

		ADD(content, axis_web_storage_text("help", said));
	}
	if (work->kept.albums->len > 1) {
		AxisWebActionRow *row = axis_web_action_row_new(NULL);

		axis_web_action_row_link(row, AXIS_WEB_ACTION_DANGER, LET_GO, "Let all of these originals go");
		ADD(content, axis_web_action_row_end(row));
	}
	return content;
}

static HtmxNode *
ask_page(
	HtmxRequest    *request,
	const KeptWork *work
){
	HtmxNode *content = HTMX_NODE(htmx_div_new());
	HtmxNode *card = axis_web_storage_card("What happens");
	HtmxNode *form = axis_web_auth_post_form(request, LET_GO);
	AxisWebActionRow *row = axis_web_action_row_new(NULL);
	g_autofree gchar *all = amount(work->kept.files, work->kept.bytes);
	g_autofree gchar *albums = axis_music_web_tags_counted(work->kept.albums->len, "album", "albums");
	g_autofree gchar *keep = axis_music_kept_for(work->kept.keep_s);
	g_autofree gchar *said = g_strdup_printf("Axis stops keeping the originals of %s: %s. As every replaced file, they stay in "
		"the .axis-recycle folder at the top of their disk for %s more. Then the next hourly cleanup deletes them for good. Axis "
		"doesn't look at the songs again before that, and changes no song.", albums, all, keep);
	g_autofree gchar *id = g_strdup_printf("%" ID, work->album);
	guint i;

	htmx_element_add_class(HTMX_ELEMENT(card), "tag-run");
	ADD(card, axis_web_storage_text(NULL, said));
	ADD(card, axis_web_storage_text("notice notice-warning", "An original here can be the only good copy of its song. "
		"Until the period is over, you can copy the files from the recycle folder. After "
		"it, this cannot be taken back."));
	ADD(card, axis_web_storage_text(NULL, "An undo needs these files too. While they are there, you can undo what Fix tags wrote to "
		"an album that is still in Axis, for the songs that are as Axis left them. After the period, Axis cannot put the old tags "
		"back."));
	ADD(content, card);
	for (i = 0; i < work->kept.albums->len; i++)
		ADD(content, album_card(g_ptr_array_index(work->kept.albums, i), FALSE));
	ADD(form, axis_web_auth_hidden("digest", work->kept.digest));
	ADD(form, axis_web_auth_hidden("album", id));
	axis_web_action_row_link(row, AXIS_WEB_ACTION_PLAIN, AXIS_MUSIC_WEB_KEPT_PAGE, "Keep the originals");
	axis_web_action_row_add(row, AXIS_WEB_ACTION_DANGER, axis_web_auth_button("Let these originals go", "button-danger"));
	ADD(form, axis_web_action_row_end(row));
	ADD(content, form);
	return content;
}

static HtmxResponse *
kept_done(
	AxisMusic   *self,
	HtmxRequest *request,
	gpointer     data
){
	KeptWork *work = data;
	g_autoptr(HtmxDiv) content = NULL;
	const gchar *title = work->ask ? "Let these originals go?" : "Originals that Axis keeps";
	HtmxNode *head;

	(void)self;
	if (g_error_matches(work->error, AXIS_MUSIC_ERROR, AXIS_MUSIC_ERROR_EXPIRED))
		return axis_web_place_redirect(request, AXIS_MUSIC_WEB_KEPT_PAGE, "kept-changed", NULL);
	if (work->error != NULL)
		return axis_web_internal_error(request, work->error);
	if (work->digest != NULL) {
		axis_web_storage_audit(request, "Fix tags: the hold of %u original files of %u albums ended", work->kept.files,
			work->kept.albums->len);
		return axis_web_place_redirect(request, AXIS_MUSIC_WEB_KEPT_PAGE, "let-go", NULL);
	}
	if (work->ask && work->kept.files == 0)
		return axis_web_place_redirect(request, AXIS_MUSIC_WEB_KEPT_PAGE, "kept-changed", NULL);
	content = htmx_div_new();
	head = HTMX_NODE(htmx_h1_new());
	htmx_node_set_text_content(head, title);
	ADD(content, head);
	if (work->ask) {
		ADD(content, ask_page(request, work));
	} else {
		HtmxNode *notice = axis_music_web_write_notice(request);

		if (notice != NULL)
			ADD(content, notice);
		ADD(content, axis_web_page_intro("Axis keeps these originals of Fix tags. Each album says "
			"why, where they are, and whether Axis deletes them by itself. Let them go when you played the songs and they are "
			"fine, or when you don't want the album any more."));
		ADD(content, list_page(work));
	}
	return axis_web_page_respond(request, title, HTMX_NODE(content));
}

/* "17", or 0 for none; -1 for anything else. */
static gint64
album_asked(const gchar *text)
{
	guint64 value = 0;

	if (text == NULL || text[0] == '\0')
		return 0;
	return g_ascii_string_to_unsigned(text, 10, 0, G_MAXINT64, &value, NULL) ? (gint64)value : -1;
}

static HtmxResponse *
handle(
	HtmxRequest *request,
	AxisMusic   *self,
	gint64       album,
	gboolean     ask,
	const gchar *digest
){
	const gchar *user = axis_web_request_get_username(request);
	KeptWork *work;

	if (album < 0)
		return axis_web_error_respond(request, 404, "Not found", "There is nothing at this address.");
	work = g_new0(KeptWork, 1);
	work->album = album;
	work->ask = ask;
	work->digest = g_strdup(digest);
	work->user = g_strdup(user != NULL && user[0] != '\0' ? user : "an administrator");
	return axis_music_web_dispatch(self, request, kept_run, kept_done, work, kept_work_free);
}

static HtmxResponse *
handle_list(HtmxRequest *request, GHashTable *params, gpointer user_data)
{
	(void)params;
	return handle(request, user_data, 0, FALSE, NULL);
}

static HtmxResponse *
handle_ask(HtmxRequest *request, GHashTable *params, gpointer user_data)
{
	(void)params;
	return handle(request, user_data, album_asked(htmx_request_get_query_param(request, "album")), TRUE, NULL);
}

static HtmxResponse *
handle_let_go(HtmxRequest *request, GHashTable *params, gpointer user_data)
{
	const gchar *digest = htmx_request_get_form_value(request, "digest");

	(void)params;
	if (digest == NULL || digest[0] == '\0' || !g_str_is_ascii(digest))
		return axis_web_error_respond(request, 400, "Nothing was changed", "Open the page of these originals again, and confirm "
			"it there.");
	return handle(request, user_data, album_asked(htmx_request_get_form_value(request, "album")), TRUE, digest);
}

void
axis_music_web_tags_kept_register(
	AxisMusic *self,
	AxisWeb   *web
){
	axis_web_route_full(web, HTMX_METHOD_GET, AXIS_MUSIC_WEB_KEPT_PAGE, AXIS_WEB_ROUTE_ADMIN, handle_list, self);
	axis_web_route_full(web, HTMX_METHOD_GET, LET_GO, AXIS_WEB_ROUTE_ADMIN, handle_ask, self);
	axis_web_route_full(web, HTMX_METHOD_POST, LET_GO, AXIS_WEB_ROUTE_ADMIN, handle_let_go, self);
}
