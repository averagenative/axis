/*
 * axis-music-web-tags-undo.c - Tag plans: a person has an album, or a run, of
 * Fix tags undone
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 *   GET  /music/tags/runs/:id/undo     what the undo of the run does, and its
 *                                      button; with album=, of one album of it
 *   POST /music/tags/runs/:id/undo     do it (digest=, album=, partial=yes)
 *   POST /music/tags/undos/:id/stop    stop it after the album in hand
 *   POST /music/tags/runs/:id/undo-values
 *                                      compare the files with the old values
 *                                      that the run recorded (album=), for an
 *                                      undo by the values
 *
 * (add-music-module, stage 6, task 8.9; design.md section 13, Undo.)  An
 * administrator's.  The page opens no file and changes nothing.  Its form
 * carries the digest of what it showed: when the undo would do something else
 * by the time of the post, nothing is confirmed (axis_music_fix_undo_confirm()).
 * How far an undo is stands on the page of its run (axis-music-web-tags-run.c),
 * with the card that is made here.
 *
 * Where no original is kept any more, the page offers the undo by the values
 * (axis-music-fix-values.c) and says in what it differs.  That one is a plan of
 * Fix tags: the press here only starts its comparison, and a person confirms it
 * on the plan's page like any other.
 */

#include "modules/music/axis-music-fix-private.h"

#include <string.h>

#include "web/axis-web-action-row.h"
#include "web/axis-web-browser-private.h"
#include "web/axis-web-place.h"
#include "web/axis-web-private.h"
#include "web/axis-web-storage-private.h"

#define ADD axis_web_storage_add
#define ID  G_GINT64_FORMAT
/* The most files that stay that a page lists by name. */
#define LEFT_MOST 100

static gint64
int_at(
	AxisDbResult *result,
	guint         row,
	guint         column
){
	gint64 value = 0;

	return axis_db_result_get_int64(result, row, column, &value) ? value : 0;
}

static gint64
number_of(const gchar *text)
{
	guint64 id = 0;

	return text != NULL && strlen(text) <= 18 && g_ascii_string_to_unsigned(text, 10, 1, G_MAXINT64, &id, NULL) ?
		(gint64)id : 0;
}

/* ── The card on the run's page ─────────────────────────────────── */

/* The columns of the undo. */
enum { N_ID, N_STATE, N_WAITS, N_UNTIL, N_STOP, N_BY, N_AT, N_ALBUMS, N_OVER, N_SAID };

gboolean
axis_music_web_undo_load(
	AxisMusic        *self,
	gint64            run,
	AxisMusicWebUndo *undo,
	GError          **error
){
	g_autoptr(AxisDbResult) may = NULL;
	g_autofree gchar *id = g_strdup_printf("%" ID, run);
	const gchar *params[1] = { id };

	memset(undo, 0, sizeof(*undo));
	if (!axis_db_pool_exec(self->pool, "SELECT u.id, u.state, u.waits_for, extract(epoch FROM u.waits_until)::bigint,"
	        " u.stop_asked::integer, u.confirmed_by, extract(epoch FROM u.confirmed_at)::bigint, u.albums,"
	        " count(a.undo_over), min(a.said) FILTER (WHERE a.undo_over IS NULL AND a.run_try_at IS NOT NULL)"
	        " FROM music_tag_undo u LEFT JOIN music_tag_album a ON a.undo_id = u.id WHERE u.id = (SELECT max(id)"
	        " FROM music_tag_undo WHERE run_id = $1::bigint) GROUP BY u.id", 1, params, &undo->undo, error) ||
	    !axis_db_pool_exec(self->pool, "SELECT a.album_id, t.title, a.said FROM music_tag_album a JOIN music_album m"
	        " ON m.id = a.album_id JOIN meta_title t ON t.id = m.title_id WHERE a.undo_left IS NOT NULL AND a.run_id ="
	        " $1::bigint ORDER BY a.place LIMIT " G_STRINGIFY(LEFT_MOST), 1,
	        params, &undo->left, error) ||
	    !axis_db_pool_exec(self->pool, "SELECT (EXISTS (SELECT 1 FROM music_tag_run WHERE state IN ('waiting', 'running')) OR"
	        " EXISTS (SELECT 1 FROM music_tag_undo WHERE state IN ('waiting', 'running')))::integer, (EXISTS (SELECT 1 FROM"
	        " music_tag_album WHERE run_id = $1::bigint AND state IN ('written', 'part_written')))::integer", 1, params, &may,
	        error)) {
		axis_music_web_undo_clear(undo);
		return FALSE;
	}
	undo->offer = int_at(may, 0, 0) == 0 && int_at(may, 0, 1) != 0;
	undo->goes_on = axis_db_result_get_n_rows(undo->undo) > 0 &&
		(strcmp(axis_db_result_get_text(undo->undo, 0, N_STATE), "waiting") == 0 ||
		 strcmp(axis_db_result_get_text(undo->undo, 0, N_STATE), "running") == 0);
	undo->runs = undo->goes_on && strcmp(axis_db_result_get_text(undo->undo, 0, N_STATE), "running") == 0;
	return TRUE;
}

void
axis_music_web_undo_clear(AxisMusicWebUndo *undo)
{
	g_clear_pointer(&undo->undo, axis_db_result_free);
	g_clear_pointer(&undo->left, axis_db_result_free);
}

HtmxNode *
axis_music_web_undo_card(
	HtmxRequest            *request,
	const AxisMusicWebUndo *undo
){
	HtmxNode *card;
	const gchar *state;
	guint i;

	if (undo->undo == NULL || axis_db_result_get_n_rows(undo->undo) == 0)
		return NULL;
	state = axis_db_result_get_text(undo->undo, 0, N_STATE);
	card = axis_web_storage_card("Its undo");
	htmx_element_add_class(HTMX_ELEMENT(card), "tag-run");
	htmx_element_set_id(HTMX_ELEMENT(card), "undo");
	{
		g_autofree gchar *when = axis_web_format_time(int_at(undo->undo, 0, N_AT) * G_USEC_PER_SEC, "");
		g_autofree gchar *albums = axis_music_web_tags_counted(int_at(undo->undo, 0, N_ALBUMS), "album", "albums");
		g_autofree gchar *far = g_strdup_printf("%" ID " of %s looked after. %s confirmed it at %s.",
			int_at(undo->undo, 0, N_OVER), albums, axis_db_result_get_text(undo->undo, 0, N_BY), when);

		ADD(card, axis_web_storage_text(NULL, undo->runs ? "Axis is putting the original files back." : undo->goes_on ?
			"The undo waits." : strcmp(state, "stopped") == 0 ? "The undo was stopped. The albums that it did not come to "
			"are as this run left them." : "The undo is done."));
		ADD(card, axis_web_storage_text(undo->goes_on ? NULL : "help", far));
	}
	if (undo->goes_on && !undo->runs)
		ADD(card, axis_music_web_write_waits(axis_db_result_get_text(undo->undo, 0, N_WAITS), int_at(undo->undo, 0, N_UNTIL),
			axis_db_result_get_text(undo->undo, 0, N_SAID)));
	if (axis_db_result_get_n_rows(undo->left) > 0) {
		HtmxUl *list = htmx_ul_new();

		ADD(card, axis_web_storage_text(NULL, "Albums with a file that did not go back:"));
		for (i = 0; i < axis_db_result_get_n_rows(undo->left); i++) {
			const gchar *said = axis_db_result_get_text(undo->left, i, 2);
			g_autofree gchar *href = g_strdup_printf("/music/tags/albums/%s", axis_db_result_get_text(undo->left, i, 0));
			g_autofree gchar *tail = g_strconcat(": ", said != NULL ? said : "a file could not go back.", NULL);
			HtmxLi *item = htmx_li_new();

			ADD(item, axis_web_browser_link(href, axis_db_result_get_text(undo->left, i, 1)));
			ADD(item, axis_music_web_tags_words(tail));
			ADD(list, item);
		}
		ADD(card, list);
	}
	if (undo->goes_on && int_at(undo->undo, 0, N_STOP) != 0) {
		ADD(card, axis_web_storage_text("notice", "It was told to stop, and ends once the album in hand is over. When that "
			"album's disk does not come back, or another program keeps one of its songs open, the undo ends after three more "
			"tries."));
	} else if (undo->goes_on) {
		AxisWebActionRow *row = axis_web_action_row_new(request);
		g_autofree gchar *path = g_strdup_printf("/music/tags/undos/%s/stop", axis_db_result_get_text(undo->undo, 0, N_ID));

		axis_web_action_row_post(row, AXIS_WEB_ACTION_PLAIN, path, "Stop the undo");
		ADD(card, axis_web_action_row_end(row));
	}
	return card;
}

/* ── The page that confirms ─────────────────────────────────────── */

typedef struct
{
	gint64           run;
	gint64           album;	/* music_tag_album, or 0 */
	gboolean         partial;
	gboolean         confirm;	/* the post */
	gchar           *digest;
	gchar           *user;
	AxisMusicFixUndo undo;
	AxisMusicFixValues values;	/* of the page: what an undo by the values would be of */
	gboolean         fix_tags;	/* the switch is on */
	gint64           back;	/* music_album of a post for one album, or 0 */
	gint64           id;
	GError          *error;
} UndoWork;

static void
undo_work_free(gpointer data)
{
	UndoWork *work = data;

	g_free(work->digest);
	g_free(work->user);
	axis_music_fix_undo_clear(&work->undo);
	axis_music_fix_values_clear(&work->values);
	g_clear_error(&work->error);
	g_free(work);
}

static void
undo_run(
	AxisMusic *self,
	gpointer   data
){
	UndoWork *work = data;

	if (!work->confirm) {
		work->fix_tags = axis_music_fix_tags(self);
		if (axis_music_fix_undo_look(self, work->run, work->album, work->partial, &work->undo, &work->error))
			(void)axis_music_fix_values_look(self, work->run, work->album, &work->values, &work->error);
		return;
	}
	if (work->album > 0) {
		g_autoptr(AxisDbResult) row = NULL;
		g_autofree gchar *id = g_strdup_printf("%" ID, work->album);
		const gchar *params[1] = { id };

		if (!axis_db_pool_exec(self->pool, "SELECT album_id FROM music_tag_album WHERE id = $1::bigint", 1, params, &row,
		        &work->error))
			return;
		work->back = int_at(row, 0, 0);
	}
	(void)axis_music_fix_undo_confirm(self, work->run, work->album, work->partial, work->digest, work->user, &work->id,
		&work->error);
}

/* What stays, by its files' names. */
static void
add_left(
	HtmxNode               *card,
	const AxisMusicFixUndo *undo
){
	HtmxUl *list = htmx_ul_new();
	guint i;

	for (i = 0; i < undo->left->len && i < LEFT_MOST; i++) {
		const AxisMusicFixUndoLeft *left = g_ptr_array_index(undo->left, i);
		g_autofree gchar *href = g_strdup_printf("/music/tags/albums/%" ID, left->album);
		g_autofree gchar *tail = left->said != NULL ? g_strconcat(": ", left->said, NULL) :
			g_strconcat(": ", axis_music_fix_file_reason_words(left->code), ". Undo that run first.", NULL);
		HtmxLi *item = htmx_li_new();

		ADD(item, axis_web_browser_link(href, left->title));
		ADD(item, axis_music_web_tags_words(tail));
		ADD(list, item);
	}
	if (undo->left->len > LEFT_MOST) {
		g_autofree gchar *more = g_strdup_printf("and %u more", undo->left->len - LEFT_MOST);

		ADD(list, htmx_li_new_with_text(more));
	}
	ADD(card, list);
}

static void
add_outcome(
	HtmxNode               *card,
	const AxisMusicFixUndo *undo
){
	g_autofree gchar *files = axis_music_web_tags_counted(undo->can, "original file", "original files");
	g_autofree gchar *albums = axis_music_web_tags_counted(undo->albums, "album", "albums");
	g_autofree gchar *bytes = axis_web_browser_format_size((guint64)undo->bytes);
	g_autofree gchar *time = axis_music_web_tags_time(axis_music_fix_run_seconds(undo->bytes, undo->can, undo->rate_mb));
	g_autofree gchar *kept = NULL;
	g_autoptr(GString) text = g_string_new(NULL);

	g_string_append_printf(text, "Axis puts back %s of %s, byte for byte, from the recycle folder. ", files, albums);
	g_string_append_printf(text, "It reads %s for that, which takes %s at %u MB a second.", bytes, time, undo->rate_mb);
	if (undo->window_start >= 0)
		g_string_append_printf(text, " It begins an album only from %02d:%02d to %02d:%02d, as the run did.",
			undo->window_start / 60, undo->window_start % 60, undo->window_end / 60, undo->window_end % 60);
	ADD(card, axis_web_storage_text(NULL, text->str));
	ADD(card, axis_web_storage_text(NULL, "The files that Axis wrote go to the recycle folder in their place, and Axis removes "
		"them there after the time that replaced files are kept, at least a day. The originals stay held until the undo ends. "
		"Your player shows the old tags again."));
	if (undo->let > 0) {
		g_autofree gchar *let = axis_music_web_tags_counted(undo->let, "of these originals", "of these originals");
		g_autofree gchar *when = axis_web_format_time(undo->let_at * G_USEC_PER_SEC, "");
		g_autofree gchar *said = g_strdup_printf("A person let %s go. Axis deletes them for good at a cleanup after %s, and they "
			"cannot be put back then. If you confirm this undo before that, Axis holds them again.", let, when);

		ADD(card, axis_web_storage_text("notice notice-warning", said));
	}
	if (undo->partial) {
		ADD(card, axis_web_storage_text(NULL, "Each file is checked before it changes places. If a song or its original is not "
			"the file that Axis knows, that song stays as it is."));
		return;
	}
	ADD(card, axis_web_storage_text(NULL, "Axis reads every file of an album before the first of them changes places. If a song "
		"or its original is not the file that Axis knows, the whole album stays as it is."));
	ADD(card, axis_web_storage_text(NULL, "A disk that fails, or a program that writes into a file just then, can still stop an "
		"album in the middle. That album then has the old tags in some files and the new tags in others, and a player may show it "
		"as two. The run's page says so, Axis keeps the originals that are left, and you can undo the album again."));
}

void
axis_music_web_values_post(
	AxisWebActionRow  *row,
	AxisWebActionKind  kind,
	gint64             run,
	gint64             tag_album,
	const gchar       *label
){
	g_autofree gchar *path = g_strdup_printf("/music/tags/runs/%" ID "/undo-values", run);
	HtmxNode *form = axis_web_action_row_post(row, kind, path, label);

	if (tag_album > 0) {
		g_autofree gchar *album = g_strdup_printf("%" ID, tag_album);

		ADD(form, axis_web_auth_hidden("album", album));
	}
}

/* The undo by the values, where no original is kept any more; %NULL when the
 * page has nothing to say of it. */
static HtmxNode *
values_card(
	HtmxRequest    *request,
	const UndoWork *work,
	gboolean        gone
){
	const AxisMusicFixValues *values = &work->values;
	const AxisMusicFixUndoLeft *first = values->left != NULL && values->left->len > 0 ? g_ptr_array_index(values->left, 0) :
		NULL;
	HtmxNode *card;
	AxisWebActionRow *row;

	if (values->albums == 0 && (!gone || first == NULL))
		return NULL;
	card = axis_web_storage_card("Undo by the values");
	htmx_element_set_id(HTMX_ELEMENT(card), "values");
	htmx_element_add_class(HTMX_ELEMENT(card), "tag-run");
	if (values->albums == 0) {
		g_autofree gchar *said = g_strdup_printf("Axis cannot write the old values of the tags back now. %s", work->album > 0 ?
			axis_music_fix_album_reason_words(first->code) : values->held > 0 ? "It still keeps an original of each album that "
			"it could do that for." : "The run has no album left that it could do that for.");

		ADD(card, axis_web_storage_text(NULL, said));
		return card;
	}
	{
		g_autofree gchar *files = axis_music_web_tags_counted(values->files, "file", "files");
		g_autofree gchar *albums = axis_music_web_tags_counted(values->albums, "album", "albums");
		g_autofree gchar *said = work->album > 0 ? g_strdup_printf("Axis keeps no original of this album any more, so it cannot "
			"bring the old files back. It can still undo %s by the values.", files) : g_strdup_printf("Axis keeps no original of "
			"%s of this run any more, so it cannot bring their old files back. It can still undo %s by the values.", albums,
			files);

		ADD(card, axis_web_storage_text(NULL, said));
	}
	ADD(card, axis_web_storage_text(NULL, AXIS_MUSIC_WEB_VALUES_WHAT " " AXIS_MUSIC_WEB_VALUES_DIFFERS));
	ADD(card, axis_web_storage_text(NULL, "A value that you or another program changed after the run stays as it is now. The next "
		"pages show it, and you can choose its old value there."));
	if (values->gone > 0) {
		g_autofree gchar *said = axis_music_web_tags_counted(values->gone, "song that the run wrote is no longer in Axis, and is "
			"not part of this.", "songs that the run wrote are no longer in Axis, and are not part of this.");

		ADD(card, axis_web_storage_text(NULL, said));
	}
	if (values->held > 0) {
		g_autofree gchar *said = axis_music_web_tags_counted(values->held, "album is not part of this, because Axis still keeps "
			"an original of it.", "albums are not part of this, because Axis still keeps originals of them.");

		ADD(card, axis_web_storage_text(NULL, said));
	}
	ADD(card, axis_web_storage_text(NULL, "First, Axis compares the files with the old values, which only reads them. Then you see "
		"each change, with the time and the room that it takes, and confirm it. Axis keeps the files that it replaces for a time, "
		"so you can undo this too."));
	if (!work->fix_tags)
		ADD(card, axis_web_storage_text("notice", "Fix tags is off. You can compare now. To write the old values, switch Fix tags "
			"on under Music settings."));
	row = axis_web_action_row_new(request);
	axis_music_web_values_post(row, AXIS_WEB_ACTION_MAIN, work->run, work->album, "Compare the old values");
	ADD(card, axis_web_action_row_end(row));
	return card;
}

static HtmxResponse *
undo_done(
	AxisMusic   *self,
	HtmxRequest *request,
	gpointer     data
){
	UndoWork *work = data;
	const AxisMusicFixUndo *undo = &work->undo;
	g_autoptr(HtmxDiv) content = NULL;
	g_autofree gchar *run = g_strdup_printf("/music/tags/runs/%" ID, work->run);
	g_autofree gchar *back = NULL;
	g_autofree gchar *here = NULL;
	const gboolean read_only = axis_storage_is_read_only_mode(self->storage);
	gboolean gone = undo->files == 0 && undo->later == 0;
	guint i;
	const gchar *title = work->partial ? "Put back the files that can be?" : work->album > 0 ? "Undo this album?" :
		"Undo this run?";
	HtmxNode *heading;
	HtmxNode *card;
	HtmxNode *values;
	AxisWebActionRow *row;

	back = work->back > 0 ? g_strdup_printf("/music/tags/albums/%" ID, work->back) : undo->album > 0 ?
		g_strdup_printf("/music/tags/albums/%" ID, undo->album) : g_strdup(run);
	if (g_error_matches(work->error, AXIS_MUSIC_ERROR, AXIS_MUSIC_ERROR_NOT_FOUND))
		return axis_web_error_respond(request, 404, "Not found", work->error->message);
	if (g_error_matches(work->error, AXIS_MUSIC_ERROR, AXIS_MUSIC_ERROR_EXPIRED))
		return axis_web_place_redirect(request, back, "undo-changed", NULL);
	/* (The second post of a double click finds the first one's undo, which the
	 * run's page shows.) */
	if (g_error_matches(work->error, AXIS_MUSIC_ERROR, AXIS_MUSIC_ERROR_IN_FLIGHT))
		return axis_web_place_redirect(request, run, "undo-goes-on", NULL);
	if (work->error != NULL && work->error->domain == AXIS_MUSIC_ERROR)
		return axis_web_error_respond(request, 409, "Nothing is undone", work->error->message);
	if (work->error != NULL)
		return axis_web_internal_error(request, work->error);
	if (work->confirm) {
		axis_web_storage_audit(request, "Fix tags: undo %" ID " of run %" ID " confirmed", work->id, work->run);
		return axis_web_place_redirect(request, run, "undo-started", NULL);
	}
	content = htmx_div_new();
	heading = HTMX_NODE(htmx_h1_new());
	htmx_node_set_text_content(heading, title);
	ADD(content, heading);
	if (undo->title != NULL)
		ADD(content, axis_web_storage_text("tag-run", undo->title));
	card = axis_web_storage_card("What happens");
	htmx_element_add_class(HTMX_ELEMENT(card), "tag-run");
	if (undo->albums > 0) {
		add_outcome(card, undo);
		if (work->partial && undo->parts > 0)
			ADD(card, axis_web_storage_text("notice notice-warning", "Some files keep the new tags, and the others get the old "
				"ones back. A player may then show the album as two."));
	} else {
		ADD(card, axis_web_storage_text("notice", undo->files == 0 && undo->later == 0 ? "Fix tags holds nothing of it any more "
			"that can be put back." : "Nothing goes back as it is now. Axis does not begin an "
			"album that has a file that cannot go back."));
	}
	ADD(content, card);
	if (undo->left->len > 0) {
		HtmxNode *stays = axis_web_storage_card("What stays as it is");

		htmx_element_add_class(HTMX_ELEMENT(stays), "tag-run");
		if (undo->parts > 0 && !work->partial)
			ADD(stays, axis_web_storage_text(NULL, "An album with one of these files is left whole, with the tags that it has "
				"now:"));
		add_left(stays, undo);
		ADD(content, stays);
	}
	for (i = 0; i < undo->left->len; i++)
		gone = gone || g_strcmp0(((const AxisMusicFixUndoLeft *)g_ptr_array_index(undo->left, i))->code, "original_gone") == 0;
	if (read_only)
		ADD(content, axis_web_storage_text("notice", "Read-only storage is on, so Axis moves no file, and you cannot confirm an "
			"undo now."));
	here = g_strconcat(run, "/undo", NULL);
	row = axis_web_action_row_new(request);
	axis_web_action_row_link(row, AXIS_WEB_ACTION_PLAIN, back, "Keep the new tags");
	if (undo->parts > 0 && !work->partial && !read_only) {
		g_autofree gchar *part = work->album > 0 ? g_strdup_printf("%s?album=%" ID "&partial=yes", here, work->album) :
			g_strconcat(here, "?partial=yes", NULL);

		axis_web_action_row_link(row, AXIS_WEB_ACTION_DANGER, part, "Put back the files that can be");
	}
	if (undo->albums > 0 && !read_only) {
		HtmxNode *form = axis_web_action_row_post(row, AXIS_WEB_ACTION_DANGER, here, work->partial ?
			"Put back these files" : work->album > 0 ? "Undo this album" : "Undo this run");

		ADD(form, axis_web_auth_hidden("digest", undo->digest));
		if (work->album > 0) {
			g_autofree gchar *album = g_strdup_printf("%" ID, work->album);

			ADD(form, axis_web_auth_hidden("album", album));
		}
		if (work->partial)
			ADD(form, axis_web_auth_hidden("partial", "yes"));
	}
	ADD(content, axis_web_action_row_end(row));
	values = values_card(request, work, gone);
	if (values != NULL)
		ADD(content, values);
	return axis_web_page_respond(request, title, HTMX_NODE(content));
}

static HtmxResponse *
open_undo(
	HtmxRequest *request,
	GHashTable  *params,
	AxisMusic   *self,
	gboolean     confirm
){
	const gint64 id = number_of(params != NULL ? g_hash_table_lookup(params, "id") : NULL);
	const gchar *album = confirm ? htmx_request_get_form_value(request, "album") : htmx_request_get_query_param(request, "album");
	const gchar *digest = confirm ? htmx_request_get_form_value(request, "digest") : NULL;
	const gchar *user = axis_web_request_get_username(request);
	UndoWork *work;

	if (id <= 0 || (album != NULL && number_of(album) <= 0))
		return axis_web_error_respond(request, 404, "Not found", "There is nothing at this address.");
	if (confirm && (digest == NULL || digest[0] == '\0' || !g_str_is_ascii(digest)))
		return axis_web_error_respond(request, 400, "Nothing is undone", "Open the undo's page again, and confirm it there.");
	work = g_new0(UndoWork, 1);
	work->run = id;
	work->album = album != NULL ? number_of(album) : 0;
	work->confirm = confirm;
	work->partial = confirm ? axis_web_storage_form_yes(request, "partial") :
		g_strcmp0(htmx_request_get_query_param(request, "partial"), "yes") == 0;
	work->digest = g_strdup(digest);
	work->user = g_strdup(user != NULL && user[0] != '\0' ? user : "an administrator");
	return axis_music_web_dispatch(self, request, undo_run, undo_done, work, undo_work_free);
}

static HtmxResponse *
handle_page(HtmxRequest *request, GHashTable *params, gpointer user_data)
{
	return open_undo(request, params, user_data, FALSE);
}

static HtmxResponse *
handle_undo(HtmxRequest *request, GHashTable *params, gpointer user_data)
{
	return open_undo(request, params, user_data, TRUE);
}

/* ── Compare the old values ─────────────────────────────────────── */

typedef struct
{
	gint64             run;
	gint64             tag_album;	/* or 0 */
	gint64             album;	/* music_album of it */
	gchar             *user;
	gint64             plan;
	AxisMusicFixAsked  asked;
	GError            *error;
} ValuesWork;

static void
values_work_free(gpointer data)
{
	ValuesWork *work = data;

	g_free(work->user);
	g_clear_error(&work->error);
	g_free(work);
}

static void
values_run(
	AxisMusic *self,
	gpointer   data
){
	ValuesWork *work = data;
	g_autoptr(AxisDbResult) row = NULL;
	g_autofree gchar *id = g_strdup_printf("%" ID, work->tag_album);
	const gchar *params[1] = { id };

	if (!axis_db_pool_exec(self->pool, "SELECT album_id FROM music_tag_album WHERE id = $1::bigint", 1, params, &row,
	        &work->error))
		return;
	if (axis_db_result_get_n_rows(row) > 0)
		work->album = int_at(row, 0, 0);
	(void)axis_music_fix_values_ask(self, work->run, work->tag_album, work->user, &work->plan, &work->asked, &work->error);
}

static HtmxResponse *
values_done(
	AxisMusic   *self,
	HtmxRequest *request,
	gpointer     data
){
	ValuesWork *work = data;
	g_autofree gchar *location = NULL;

	(void)self;
	if (g_error_matches(work->error, AXIS_MUSIC_ERROR, AXIS_MUSIC_ERROR_NOT_FOUND))
		return axis_web_error_respond(request, 404, "Not found", work->error->message);
	if (work->error != NULL && work->error->domain == AXIS_MUSIC_ERROR)
		return axis_web_error_respond(request, 409, "Nothing is compared", work->error->message);
	if (work->error != NULL)
		return axis_web_internal_error(request, work->error);
	if (work->asked == AXIS_MUSIC_FIX_ASKED_HELD && work->album > 0) {
		location = g_strdup_printf("/music/tags/albums/%" ID, work->album);
		return axis_web_place_redirect(request, location, "held", NULL);
	}
	if (work->asked == AXIS_MUSIC_FIX_ASKED_HELD)
		return axis_web_error_respond(request, 409, "Nothing is compared", "A running comparison has at least one of these "
			"albums. Wait until it ends, or stop it under Music, Tag plans.");
	if (work->asked == AXIS_MUSIC_FIX_ASKED_STARTED)
		axis_web_storage_audit(request, "Fix tags: comparison %" ID " with the old values of run %" ID " started", work->plan,
			work->run);
	location = g_strdup_printf("/music/tags/plans/%" ID, work->plan);
	return axis_web_place_redirect(request, location, work->asked == AXIS_MUSIC_FIX_ASKED_STARTED ? "started" : "running", NULL);
}

static HtmxResponse *
handle_values(HtmxRequest *request, GHashTable *params, gpointer user_data)
{
	const gint64 id = number_of(params != NULL ? g_hash_table_lookup(params, "id") : NULL);
	const gchar *album = htmx_request_get_form_value(request, "album");
	const gchar *user = axis_web_request_get_username(request);
	ValuesWork *work;

	if (id <= 0 || (album != NULL && number_of(album) <= 0))
		return axis_web_error_respond(request, 404, "Not found", "There is nothing at this address.");
	work = g_new0(ValuesWork, 1);
	work->run = id;
	work->tag_album = number_of(album);
	work->user = g_strdup(user != NULL && user[0] != '\0' ? user : "an administrator");
	return axis_music_web_dispatch(user_data, request, values_run, values_done, work, values_work_free);
}

/* ── Stop the undo ──────────────────────────────────────────────── */

typedef struct
{
	gint64   id;
	gint64   run;	/* 0: there is no such undo */
	gboolean did;
	GError  *error;
} StopWork;

static void
stop_work_free(gpointer data)
{
	StopWork *work = data;

	g_clear_error(&work->error);
	g_free(work);
}

static void
stop_run(
	AxisMusic *self,
	gpointer   data
){
	StopWork *work = data;
	g_autoptr(AxisDbResult) row = NULL;
	g_autofree gchar *id = g_strdup_printf("%" ID, work->id);
	const gchar *params[1] = { id };

	if (!axis_db_pool_exec(self->pool, "SELECT run_id FROM music_tag_undo WHERE id = $1::bigint", 1, params, &row,
	        &work->error) || axis_db_result_get_n_rows(row) == 0)
		return;
	work->run = int_at(row, 0, 0);
	work->did = axis_music_fix_undo_stop(self, work->id, &work->error);
	if (g_error_matches(work->error, AXIS_MUSIC_ERROR, AXIS_MUSIC_ERROR_NOT_FOUND))
		g_clear_error(&work->error);
}

static HtmxResponse *
stop_done(
	AxisMusic   *self,
	HtmxRequest *request,
	gpointer     data
){
	StopWork *work = data;
	g_autofree gchar *run = g_strdup_printf("/music/tags/runs/%" ID, work->run);

	(void)self;
	if (work->error != NULL)
		return axis_web_internal_error(request, work->error);
	if (work->run == 0)
		return axis_web_error_respond(request, 404, "Not found", "There is no such undo.");
	if (work->did)
		axis_web_storage_audit(request, "Fix tags: undo %" ID " told to stop", work->id);
	return axis_web_place_redirect(request, run, work->did ? "undo-stopping" : "undo-ended", NULL);
}

static HtmxResponse *
handle_stop(HtmxRequest *request, GHashTable *params, gpointer user_data)
{
	const gint64 id = number_of(params != NULL ? g_hash_table_lookup(params, "id") : NULL);
	StopWork *work;

	if (id <= 0)
		return axis_web_error_respond(request, 404, "Not found", "There is nothing at this address.");
	work = g_new0(StopWork, 1);
	work->id = id;
	return axis_music_web_dispatch(user_data, request, stop_run, stop_done, work, stop_work_free);
}

void
axis_music_web_tags_undo_register(
	AxisMusic *self,
	AxisWeb   *web
){
	axis_web_route_full(web, HTMX_METHOD_GET, "/music/tags/runs/:id/undo", AXIS_WEB_ROUTE_ADMIN, handle_page, self);
	axis_web_route_full(web, HTMX_METHOD_POST, "/music/tags/runs/:id/undo", AXIS_WEB_ROUTE_ADMIN, handle_undo, self);
	axis_web_route_full(web, HTMX_METHOD_POST, "/music/tags/runs/:id/undo-values", AXIS_WEB_ROUTE_ADMIN, handle_values, self);
	axis_web_route_full(web, HTMX_METHOD_POST, "/music/tags/undos/:id/stop", AXIS_WEB_ROUTE_ADMIN, handle_stop, self);
}
