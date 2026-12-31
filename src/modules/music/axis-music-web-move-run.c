/*
 * axis-music-web-move-run.c - Album names: the switch, a person's yes to a
 * plan, the runs and their undo
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 *   GET  /music/settings/rename-albums  what switching Rename albums on
 *                                       permits, and the button that does it
 *   POST /music/settings/rename-albums  switch=on (from that page), or off
 *   POST /music/names/plans/:id/run     rename what the plan's page showed
 *                                       (digest=, from=)
 *   GET  /music/names/runs/:id          how far it is, and what came of each
 *                                       album
 *   POST /music/names/runs/:id/stop     stop it after the album in hand
 *   GET  /music/names/runs/:id/undo     what its undo does, or with album= that
 *                                       of one album, and its button
 *   POST /music/names/runs/:id/undo     do it (digest=, album=)
 *
 * (add-music-module, stage 6, task 8.12; design.md section 13, Names and
 * folders.)  An administrator's.  A plan's page is the question, and its form
 * carries the digest of what it showed: when the plan is another by the time
 * of the post, nothing is confirmed.
 *
 * The notice, for administrators, is read from the same rows:
 *   music.rename_part  an album is in between its old names and its new ones
 */

#include "modules/music/axis-music-move.h"

#include <string.h>

#include "library/axis-library-name.h"
#include "library/axis-library.h"

#include "web/axis-web-action-row.h"
#include "web/axis-web-attention.h"
#include "web/axis-web-browser-private.h"
#include "web/axis-web-place.h"
#include "web/axis-web-private.h"
#include "web/axis-web-renames.h"
#include "web/axis-web-storage-private.h"
#include "web/axis-web-table.h"
#include "web/axis-web-text.h"
#include "web/axis-web-titles.h"

#define ADD axis_web_storage_add
#define ID  G_GINT64_FORMAT

#define SWITCH_PAGE  "/music/settings/rename-albums"
#define SWITCH_PLACE "rename-albums"
#define NAMES_PAGE   "/music/names"
#define PLANS        NAMES_PAGE "/plans"
#define RUNS         NAMES_PAGE "/runs"

/* Albums on a run's page, and files that stay on an undo's. */
#define ALBUMS_PAGE 100
#define LEFT_MOST   100
/* Files with both their names on an undo's page. */
#define NAMES_MOST  500

#define REPAIRS "While Rename albums is off, Axis still finishes or puts back the album that it had in hand, and you can " \
	"still undo a run."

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

static HtmxNode *
heading(
	guint        level,
	const gchar *text
){
	HtmxNode *node = HTMX_NODE(level == 1 ? htmx_h1_new() : htmx_h2_new());

	htmx_node_set_text_content(node, text);
	return node;
}

static HtmxNode *
text_node(const gchar *text)
{
	HtmxBdi *node = htmx_bdi_new();

	ADD(node, axis_web_breakable(text));
	return HTMX_NODE(node);
}

static HtmxNode *
path_node(const gchar *stored)
{
	g_autofree gchar *shown = axis_library_name_display(stored);

	return text_node(shown);
}

HtmxNode *
axis_music_web_move_notice(HtmxRequest *request)
{
	static const struct
	{
		const gchar *word;
		const gchar *text;
	} notices[] = {
		{ "rename-started", "Confirmed. Axis renames the files in the background, and you can leave this page." },
		{ "rename-changed", "Nothing was confirmed and nothing is renamed: the plan changed since the page was shown. This is "
		  "the plan as it is now." },
		{ "rename-goes-on", "Nothing more was started: Axis is renaming albums already." },
		{ "rename-stopping", "Axis was told to stop. The album in hand is finished first." },
		{ "rename-ended", "There was nothing to stop: that run is over." },
		{ "undo-started", "Confirmed. Axis puts the old names back in the background, and you can leave this page." },
		{ "undo-changed", "Nothing was confirmed and nothing is undone: what the undo would do changed since the page was "
		  "shown. Open it again." }
	};
	const gchar *done = htmx_request_get_query_param(request, "done");
	guint i;

	for (i = 0; i < G_N_ELEMENTS(notices); i++) {
		if (g_strcmp0(done, notices[i].word) == 0)
			return axis_web_storage_text("notice notice-ok", notices[i].text);
	}
	return NULL;
}

/* ── The switch ─────────────────────────────────────────────────── */

HtmxNode *
axis_music_web_move_switch_card(
	AxisMusic   *self,
	HtmxRequest *request
){
	HtmxNode *card = axis_web_storage_card("Rename albums");
	AxisWebActionRow *row = axis_web_action_row_new(request);
	const gboolean on = axis_music_move_on(self);

	htmx_element_set_id(HTMX_ELEMENT(card), SWITCH_PLACE);
	ADD(card, axis_web_storage_text(NULL, on ? "Rename albums is on. Axis may rename the files and folders of albums that are "
		"in your Music folders, only through a plan that a person reviewed and confirmed." : "Rename albums is off. Axis "
		"renames no file or folder that is in your Music folders already."));
	ADD(card, axis_web_storage_text("help", REPAIRS));
	if (on)
		ADD(axis_web_action_row_post(row, AXIS_WEB_ACTION_PLAIN, SWITCH_PAGE, "Switch Rename albums off"),
			axis_web_auth_hidden("switch", "off"));
	else
		axis_web_action_row_link(row, AXIS_WEB_ACTION_PLAIN, SWITCH_PAGE, "Switch Rename albums on");
	axis_web_action_row_link(row, AXIS_WEB_ACTION_PLAIN, NAMES_PAGE, "Open Album names");
	ADD(card, axis_web_action_row_end(row));
	return card;
}

typedef struct
{
	gboolean  saving;
	gboolean  on;
	GError   *error;
} SwitchWork;

static void
switch_work_free(gpointer data)
{
	SwitchWork *work = data;

	g_clear_error(&work->error);
	g_free(work);
}

static void
switch_run(
	AxisMusic *self,
	gpointer   data
){
	SwitchWork *work = data;

	/* (A run that goes on finds it off before its next album.) */
	if (work->saving)
		(void)axis_settings_set(self->settings, AXIS_MUSIC_SETTING_RENAME_ALBUMS, work->on ? "true" : "false", &work->error);
}

static HtmxResponse *
switch_done(
	AxisMusic   *self,
	HtmxRequest *request,
	gpointer     data
){
	SwitchWork *work = data;
	g_autoptr(HtmxDiv) content = NULL;
	HtmxNode *card;
	AxisWebActionRow *row;

	if (work->error != NULL)
		return axis_web_internal_error(request, work->error);
	if (work->saving) {
		axis_web_storage_audit(request, "Rename albums switched %s", work->on ? "on" : "off");
		return axis_web_place_redirect(request, "/music/settings", "saved", SWITCH_PLACE);
	}
	if (axis_music_move_on(self))
		return axis_web_place_redirect(request, "/music/settings", NULL, SWITCH_PLACE);
	content = htmx_div_new();
	ADD(content, heading(1, "Switch Rename albums on?"));
	card = axis_web_storage_card("What it permits");
	ADD(card, axis_web_storage_text(NULL, "Axis may then rename the files of albums in your Music folders, and move their folders, "
		"only through a plan that a person reviewed and confirmed. The switch itself renames nothing."));
	ADD(card, axis_web_storage_text(NULL, "Axis never replaces a file or a folder: when a name is taken, that album keeps its old "
		"names. It moves nothing to another disk, and it does not change what is in a file."));
	ADD(card, axis_web_storage_text(NULL, "A playlist or a cue sheet that names songs by their paths does not find them after a "
		"rename. Undo gives each file its old name back."));
	ADD(card, axis_web_storage_text(NULL, "You can switch it off again at any time. " REPAIRS));
	ADD(content, card);
	row = axis_web_action_row_new(request);
	ADD(axis_web_action_row_post(row, AXIS_WEB_ACTION_MAIN, SWITCH_PAGE, "Switch Rename albums on"),
		axis_web_auth_hidden("switch", "on"));
	axis_web_action_row_link(row, AXIS_WEB_ACTION_PLAIN, "/music/settings#" SWITCH_PLACE, "Leave it off");
	ADD(content, axis_web_action_row_end(row));
	return axis_web_page_respond(request, "Switch Rename albums on?", HTMX_NODE(content));
}

static HtmxResponse *
handle_switch_page(HtmxRequest *request, GHashTable *params, gpointer user_data)
{
	(void)params;
	return axis_music_web_dispatch(user_data, request, switch_run, switch_done, g_new0(SwitchWork, 1), switch_work_free);
}

static HtmxResponse *
handle_switch(HtmxRequest *request, GHashTable *params, gpointer user_data)
{
	const gchar *asked = htmx_request_get_form_value(request, "switch");
	SwitchWork *work;

	(void)params;
	if (g_strcmp0(asked, "on") != 0 && g_strcmp0(asked, "off") != 0)
		return axis_web_error_respond(request, 400, "Not changed", "Open Music settings again, and switch Rename albums on "
			"or off there.");
	work = g_new0(SwitchWork, 1);
	work->saving = TRUE;
	work->on = strcmp(asked, "on") == 0;
	return axis_music_web_dispatch(user_data, request, switch_run, switch_done, work, switch_work_free);
}

/* ── The yes, on the plan's page ────────────────────────────────── */

HtmxNode *
axis_music_web_move_confirm_card(
	AxisMusic                *self,
	HtmxRequest              *request,
	gint64                    plan,
	gint                      from,
	const AxisMusicMoveBatch *batch,
	guint                     made,
	guint                     emptied
){
	HtmxNode *card;
	AxisWebActionRow *row;
	g_autoptr(GString) text = g_string_new(NULL);
	g_autofree gchar *files = NULL;
	g_autofree gchar *folders = NULL;
	g_autofree gchar *albums = NULL;
	g_autofree gchar *path = NULL;
	g_autofree gchar *from_text = NULL;
	HtmxNode *form;

	if (batch->albums == 0)
		return NULL;
	card = axis_web_storage_card("Rename the albums on this page?");
	row = axis_web_action_row_new(request);
	htmx_element_add_class(HTMX_ELEMENT(card), "tag-run");
	htmx_element_set_id(HTMX_ELEMENT(card), "confirm");
	albums = axis_music_web_tags_counted(batch->albums, "album", "albums");
	files = axis_music_web_tags_counted(batch->renamed, "file", "files");
	folders = axis_music_web_tags_counted(batch->folders, "folder", "folders");
	g_string_append_printf(text, "Axis renames %s and moves or renames %s of %s, each within its disk.", files, folders, albums);
	if (made > 0) {
		g_autofree gchar *n = axis_music_web_tags_counted(made, "new folder", "new folders");

		g_string_append_printf(text, " It makes %s.", n);
	}
	if (emptied > 0)
		g_string_append(text, " A folder that everything was taken out of is removed, and one that holds anything stays.");
	ADD(card, axis_web_storage_text(NULL, text->str));
	ADD(card, axis_web_storage_text(NULL, "Every other file in an album's folder goes with it. Axis replaces nothing: when a new "
		"name is taken by then, or anything of an album is not as this page shows, that album keeps its old names, and the run "
		"goes on with the next."));
	ADD(card, axis_web_storage_text("notice notice-warning", "Players that keep playlists by file path lose these songs from "
		"them. A cue sheet or a playlist in a folder still names the songs by their old names."));
	if (axis_storage_is_read_only_mode(self->storage)) {
		ADD(card, axis_web_storage_text("notice", "Read-only storage is on, so Axis renames nothing, and you cannot confirm this "
			"now."));
		return card;
	}
	if (!axis_music_move_on(self)) {
		ADD(card, axis_web_storage_text("notice", "Rename albums is off in Music settings, so you cannot confirm this now."));
		axis_web_action_row_link(row, AXIS_WEB_ACTION_PLAIN, SWITCH_PAGE, "Switch Rename albums on");
		ADD(card, axis_web_action_row_end(row));
		return card;
	}
	path = g_strdup_printf(PLANS "/%" ID "/run", plan);
	from_text = g_strdup_printf("%d", from);
	form = axis_web_action_row_post(row, AXIS_WEB_ACTION_MAIN, path, "Rename these files");
	ADD(form, axis_web_auth_hidden("digest", batch->digest));
	ADD(form, axis_web_auth_hidden("from", from_text));
	ADD(card, axis_web_action_row_end(row));
	return card;
}

typedef struct
{
	gint64   id;	/* the plan, or the run */
	gint     from;
	gchar   *digest;
	gchar   *user;
	gint64   run;
	gboolean did;
	GError  *error;
} PressWork;

static void
press_work_free(gpointer data)
{
	PressWork *work = data;

	g_free(work->digest);
	g_free(work->user);
	g_clear_error(&work->error);
	g_free(work);
}

static gchar *
user_of(HtmxRequest *request)
{
	const gchar *user = axis_web_request_get_username(request);

	return g_strdup(user != NULL && user[0] != '\0' ? user : "an administrator");
}

/* The run that is active, or 0. */
static gint64
active_run(AxisMusic *self)
{
	g_autoptr(AxisDbResult) row = NULL;

	return axis_db_pool_exec(self->pool, "SELECT id FROM music_move_run WHERE state = 'active'", 0, NULL, &row, NULL) &&
		axis_db_result_get_n_rows(row) > 0 ? int_at(row, 0, 0) : 0;
}

static void
confirm_run(
	AxisMusic *self,
	gpointer   data
){
	PressWork *work = data;

	(void)axis_music_move_confirm(self, work->id, work->from, work->digest, work->user, &work->run, &work->error);
	/* (The second post of a double click finds the first one's run.) */
	if (g_error_matches(work->error, AXIS_MUSIC_ERROR, AXIS_MUSIC_ERROR_IN_FLIGHT))
		work->run = active_run(self);
}

static HtmxResponse *
confirm_done(
	AxisMusic   *self,
	HtmxRequest *request,
	gpointer     data
){
	PressWork *work = data;
	g_autofree gchar *plan = g_strdup_printf(PLANS "/%" ID, work->id);
	g_autofree gchar *run = g_strdup_printf(RUNS "/%" ID, work->run);

	(void)self;
	if (g_error_matches(work->error, AXIS_MUSIC_ERROR, AXIS_MUSIC_ERROR_NOT_FOUND))
		return axis_web_error_respond(request, 404, "Not found", work->error->message);
	if (g_error_matches(work->error, AXIS_MUSIC_ERROR, AXIS_MUSIC_ERROR_EXPIRED))
		return axis_web_place_redirect(request, plan, "rename-changed", NULL);
	if (g_error_matches(work->error, AXIS_MUSIC_ERROR, AXIS_MUSIC_ERROR_IN_FLIGHT) && work->run > 0)
		return axis_web_place_redirect(request, run, "rename-goes-on", NULL);
	if (work->error != NULL && work->error->domain == AXIS_MUSIC_ERROR)
		return axis_web_error_respond(request, 409, "Nothing is renamed", work->error->message);
	if (work->error != NULL)
		return axis_web_internal_error(request, work->error);
	axis_web_storage_audit(request, "Rename albums: run %" ID " of plan %" ID " confirmed", work->run, work->id);
	return axis_web_place_redirect(request, run, "rename-started", NULL);
}

static HtmxResponse *
handle_confirm(HtmxRequest *request, GHashTable *params, gpointer user_data)
{
	const gint64 id = number_of(params != NULL ? g_hash_table_lookup(params, "id") : NULL);
	const gchar *digest = htmx_request_get_form_value(request, "digest");
	PressWork *work;

	if (id == 0)
		return axis_web_error_respond(request, 404, "Not found", "There is nothing at this address.");
	if (digest == NULL || digest[0] == '\0' || !g_str_is_ascii(digest))
		return axis_web_error_respond(request, 400, "Nothing is renamed", "Open the plan again, and confirm it there.");
	work = g_new0(PressWork, 1);
	work->id = id;
	work->from = (gint)MIN(number_of(htmx_request_get_form_value(request, "from")), (gint64)G_MAXINT);
	work->digest = g_strdup(digest);
	work->user = user_of(request);
	return axis_music_web_dispatch(user_data, request, confirm_run, confirm_done, work, press_work_free);
}

static void
stop_run(
	AxisMusic *self,
	gpointer   data
){
	PressWork *work = data;

	(void)axis_music_move_stop(self, work->id, work->user, &work->did, &work->error);
}

static HtmxResponse *
stop_done(
	AxisMusic   *self,
	HtmxRequest *request,
	gpointer     data
){
	PressWork *work = data;
	g_autofree gchar *run = g_strdup_printf(RUNS "/%" ID, work->id);

	(void)self;
	if (work->error != NULL)
		return axis_web_internal_error(request, work->error);
	if (work->did)
		axis_web_storage_audit(request, "Rename albums: run %" ID " told to stop", work->id);
	return axis_web_place_redirect(request, run, work->did ? "rename-stopping" : "rename-ended", NULL);
}

static HtmxResponse *
handle_stop(HtmxRequest *request, GHashTable *params, gpointer user_data)
{
	const gint64 id = number_of(params != NULL ? g_hash_table_lookup(params, "id") : NULL);
	PressWork *work;

	if (id == 0)
		return axis_web_error_respond(request, 404, "Not found", "There is nothing at this address.");
	work = g_new0(PressWork, 1);
	work->id = id;
	work->user = user_of(request);
	return axis_music_web_dispatch(user_data, request, stop_run, stop_done, work, press_work_free);
}

/* ── A run ──────────────────────────────────────────────────────── */

HtmxNode *
axis_music_web_move_runs(AxisDbResult *runs)
{
	HtmxNode *card;
	HtmxUl *list;
	guint i;

	if (runs == NULL || axis_db_result_get_n_rows(runs) == 0)
		return NULL;
	card = axis_web_storage_card("Runs");
	list = htmx_ul_new();
	for (i = 0; i < axis_db_result_get_n_rows(runs); i++) {
		const gchar *state = axis_db_result_get_text(runs, i, 2);
		g_autofree gchar *href = g_strdup_printf(RUNS "/%s", axis_db_result_get_text(runs, i, 0));
		g_autofree gchar *when = axis_web_format_time(int_at(runs, i, 4) * G_USEC_PER_SEC, "");
		g_autofree gchar *label = g_strdup_printf("%s, confirmed at %s", int_at(runs, i, 1) != 0 ? "Undo" : "Rename", when);
		g_autofree gchar *tail = g_strdup_printf(" by %s: %s", axis_db_result_get_text(runs, i, 3),
			strcmp(state, "active") == 0 ? "goes on" : strcmp(state, "stopped") == 0 ? "stopped" : "done");
		HtmxLi *item = htmx_li_new();

		ADD(item, axis_web_browser_link(href, label));
		ADD(item, axis_music_web_tags_words(tail));
		ADD(list, item);
	}
	ADD(card, list);
	return card;
}

typedef struct
{
	gint64        id;
	guint         page;
	AxisDbResult *run;	/* no row: there is no such run */
	AxisDbResult *albums;
	GPtrArray    *parts;	/* AxisLibraryRename: those renamed in part */
	gboolean      busy;	/* any run is active */
	GError       *error;
} RunWork;

enum { R_PLAN, R_LABEL, R_UNDO, R_OF, R_STATE, R_STOP, R_BY, R_AT, R_WAITS, R_UNTIL, R_ALL, R_MOVED, R_BACK, R_NOT, R_PART,
	R_CAN };
enum { A_ROW, A_ALBUM, A_TITLE, A_STATE, A_REASON, A_SAID, A_FROM, A_TO, A_CAN, A_WAITS, A_WAITS_FOR };

static void
run_work_free(gpointer data)
{
	RunWork *work = data;

	g_clear_pointer(&work->run, axis_db_result_free);
	g_clear_pointer(&work->albums, axis_db_result_free);
	g_clear_pointer(&work->parts, g_ptr_array_unref);
	g_clear_error(&work->error);
	g_free(work);
}

/* An album of a run that nothing took back. */
#define CAN_UNDO "(a.state = 'moved' AND a.undo_of IS NULL AND NOT EXISTS (SELECT 1 FROM music_move_album u WHERE" \
	" u.undo_of = a.id AND u.state NOT IN ('not_moved', 'put_back')))"

static void
page_run(
	AxisMusic *self,
	gpointer   data
){
	RunWork *work = data;
	g_autofree gchar *id = g_strdup_printf("%" ID, work->id);
	g_autofree gchar *offset = g_strdup_printf("%u", (work->page - 1) * ALBUMS_PAGE);
	g_autofree gchar *where = g_strdup_printf("a.run_id = %" ID " AND a.state = 'part_moved'", work->id);
	const gchar *params[3] = { id, G_STRINGIFY(ALBUMS_PAGE), offset };

	if (!axis_db_pool_exec(self->pool, "SELECT r.plan_id, p.label, r.undo::integer, r.of_run, r.state, r.stop_asked::integer,"
	        " r.confirmed_by, extract(epoch FROM r.confirmed_at)::bigint, r.waits_for, extract(epoch FROM r.wait_until)::bigint,"
	        " count(a.id), count(*) FILTER (WHERE a.state = 'moved'), count(*) FILTER (WHERE a.state = 'put_back'), count(*)"
	        " FILTER (WHERE a.state = 'not_moved'), count(*) FILTER (WHERE a.state = 'part_moved'), count(*) FILTER (WHERE "
	        CAN_UNDO ") FROM music_move_run r JOIN music_move_plan p ON p.id = r.plan_id LEFT JOIN music_move_album a"
	        " ON a.run_id = r.id WHERE r.id = $1::bigint GROUP BY r.id, p.label", 1, params, &work->run, &work->error) ||
	    !axis_db_pool_exec(self->pool, "SELECT a.id, a.album_id, t.title, a.state, a.reason, a.said, a.folder_from, a.folder_to,"
	        " " CAN_UNDO "::integer, (a.try_at IS NOT NULL)::integer, a.waits_for FROM music_move_album a JOIN music_album m ON m.id ="
	        " a.album_id JOIN meta_title t ON t.id = m.title_id WHERE a.run_id = $1::bigint ORDER BY a.state <> 'part_moved',"
	        " a.place, a.id LIMIT $2::bigint OFFSET $3::bigint", 3, params, &work->albums, &work->error) ||
	    !axis_library_renames_list(self->pool, NULL, 0, where, &work->parts, &work->error))
		return;
	work->busy = active_run(self) != 0;
}

static const gchar *
album_state(
	const gchar *state,
	gboolean     undo,
	gboolean     over
){
	if (strcmp(state, "planned") == 0)
		return over ? "Not begun" : "Waits";
	if (strcmp(state, "moving") == 0 || strcmp(state, "tidying") == 0)
		return "In hand";
	if (strcmp(state, "putting_back") == 0)
		return "Goes back";
	if (strcmp(state, "moved") == 0)
		return undo ? "Has its old names" : "Renamed";
	if (strcmp(state, "put_back") == 0)
		return undo ? "Kept its new names" : "Has its old names again";
	return strcmp(state, "part_moved") == 0 ? "Renamed in part" : undo ? "Kept its new names" : "Kept its old names";
}

static gchar *
run_href(
	guint    page,
	gpointer data
){
	const RunWork *work = data;

	return g_strdup_printf(RUNS "/%" ID "?page=%u", work->id, page);
}

/* Where the files of an album are that is renamed in part, and what gets it out of
 * that. */
static void
add_part(
	HtmxTd    *cell,
	GPtrArray *parts,
	gint64     row,
	gboolean   looks,
	gboolean   waits
){
	guint i;

	for (i = 0; i < parts->len; i++) {
		const AxisLibraryRename *part = g_ptr_array_index(parts, i);
		HtmxNode *files;
		HtmxP *where;

		if (part->move_album != row)
			continue;
		files = axis_web_renames_files(part);
		where = htmx_p_new();
		ADD(where, axis_music_web_tags_words(part->folder_lost ? "The folder " : "In the folder "));
		ADD(where, text_node(part->folder));
		ADD(where, axis_music_web_tags_words(part->folder_lost ? files != NULL ? " was not there at the last look. In it:" :
			" was not there at the last look." : files != NULL ? ":" : ", each file has the name that it had."));
		ADD(cell, where);
		if (files != NULL)
			ADD(cell, files);
		if (looks)
			ADD(cell, axis_web_storage_text("help", waits && part->may_wait ? "Axis tries again every hour. Nothing else waits for "
				"this album. If the disk never gives the folder back, you can remove the album, its library folder or its disk from "
				"Axis. The page that removes it says what stays where." : part->folder_lost ? "Put the folder back at that path, or "
				"make a folder there and move the same files into it. Axis looks every hour, and then gives each file its old name. "
				"Axis doesn't take a copy for the file: give copies their old names yourself." : "Axis looks every hour. Make one of a file's two names free, and put back "
				"what is missing. Axis then gives each file one of its names."));
	}
}

static HtmxResponse *
page_done(
	AxisMusic   *self,
	HtmxRequest *request,
	gpointer     data
){
	static const AxisWebColumn columns[] = {
		{ "Album", AXIS_WEB_COL_NAME },
		{ "State", AXIS_WEB_COL_STATE },
		{ "Folder", AXIS_WEB_COL_NAME },
		{ "", AXIS_WEB_COL_ACTIONS },
		{ NULL, 0 }
	};
	RunWork *work = data;
	g_autoptr(HtmxDiv) content = NULL;
	g_autofree gchar *here = g_strdup_printf(RUNS "/%" ID, work->id);
	g_autofree gchar *title = NULL;
	AxisWebActionRow *row;
	HtmxNode *notice;
	HtmxNode *card;
	HtmxNode *table;
	HtmxTbody *body;
	const gchar *state;
	gboolean undo;
	gboolean active;
	guint i;

	(void)self;
	if (work->error != NULL)
		return axis_web_internal_error(request, work->error);
	if (axis_db_result_get_n_rows(work->run) == 0)
		return axis_web_error_respond(request, 404, "Not found", "There is no such run.");
	undo = int_at(work->run, 0, R_UNDO) != 0;
	state = axis_db_result_get_text(work->run, 0, R_STATE);
	active = strcmp(state, "active") == 0;
	content = htmx_div_new();
	title = g_strdup_printf("%s: %s", undo ? "Old names put back" : "New names given", axis_db_result_get_text(work->run, 0,
		R_LABEL));
	ADD(content, heading(1, title));
	notice = axis_music_web_move_notice(request);
	if (notice != NULL)
		ADD(content, notice);
	card = axis_web_storage_card("The run");
	htmx_element_add_class(HTMX_ELEMENT(card), "tag-run");
	{
		const gint64 all = int_at(work->run, 0, R_ALL);
		g_autofree gchar *when = axis_web_format_time(int_at(work->run, 0, R_AT) * G_USEC_PER_SEC, "");
		g_autofree gchar *by = g_strdup_printf("%s confirmed it at %s.", axis_db_result_get_text(work->run, 0, R_BY), when);
		g_autofree gchar *albums = axis_music_web_tags_counted(all, "album", "albums");
		g_autoptr(GString) text = g_string_new(NULL);

		ADD(card, axis_web_storage_text(NULL, active ? undo ? "Axis is putting the old names back." : "Axis is renaming the "
			"albums." : strcmp(state, "stopped") == 0 ? "It was stopped. The albums that it did not come to are as they were." :
			"It is done."));
		g_string_append_printf(text, "Of %s, %" ID " %s", albums, int_at(work->run, 0, R_MOVED), undo ? "have their old names "
			"again" : "are renamed");
		if (int_at(work->run, 0, R_BACK) > 0)
			g_string_append_printf(text, ", %" ID " %s after an error", int_at(work->run, 0, R_BACK), undo ? "kept their new names" :
				"have their old names again");
		if (int_at(work->run, 0, R_NOT) > 0)
			g_string_append_printf(text, ", %" ID " were not touched", int_at(work->run, 0, R_NOT));
		if (int_at(work->run, 0, R_PART) > 0)
			g_string_append_printf(text, ", %" ID " are renamed in part", int_at(work->run, 0, R_PART));
		g_string_append_c(text, '.');
		ADD(card, axis_web_storage_text(NULL, text->str));
		ADD(card, axis_web_storage_text("help", by));
	}
	if (active && axis_db_result_get_text(work->run, 0, R_WAITS) != NULL) {
		g_autofree gchar *when = axis_web_format_time(int_at(work->run, 0, R_UNTIL) * G_USEC_PER_SEC, "");
		g_autofree gchar *text = g_strdup_printf("It waits: %s Axis looks again at %s.", axis_db_result_get_text(work->run, 0,
			R_WAITS), when);

		ADD(card, axis_web_storage_text("notice", text));
	}
	if (active && int_at(work->run, 0, R_STOP) != 0)
		ADD(card, axis_web_storage_text("notice", "It was told to stop, and ends once the album in hand is over."));
	row = axis_web_action_row_new(request);
	if (active)
		axis_web_action_row_link(row, AXIS_WEB_ACTION_PLAIN, here, "Look again");
	{
		g_autofree gchar *plan = g_strdup_printf(PLANS "/%s", axis_db_result_get_text(work->run, 0, R_PLAN));

		axis_web_action_row_link(row, AXIS_WEB_ACTION_PLAIN, plan, "Open the plan");
	}
	if (undo) {
		g_autofree gchar *of = g_strdup_printf(RUNS "/%s", axis_db_result_get_text(work->run, 0, R_OF));

		axis_web_action_row_link(row, AXIS_WEB_ACTION_PLAIN, of, "Open the run that it undoes");
	}
	if (active && int_at(work->run, 0, R_STOP) == 0) {
		g_autofree gchar *path = g_strconcat(here, "/stop", NULL);

		axis_web_action_row_post(row, AXIS_WEB_ACTION_PLAIN, path, undo ? "Stop the undo" : "Stop the run");
	}
	if (!work->busy && int_at(work->run, 0, R_CAN) > 0) {
		g_autofree gchar *path = g_strconcat(here, "/undo", NULL);

		axis_web_action_row_link(row, AXIS_WEB_ACTION_DANGER, path, "Undo this run");
	}
	ADD(card, axis_web_action_row_end(row));
	ADD(content, card);
	table = axis_web_table_new("music-name-run", columns);
	body = htmx_tbody_new();
	for (i = 0; i < axis_db_result_get_n_rows(work->albums); i++) {
		const gchar *its = axis_db_result_get_text(work->albums, i, A_STATE);
		const gchar *reason = axis_music_move_reason_text(axis_db_result_get_text(work->albums, i, A_REASON));
		const gchar *said = axis_db_result_get_text(work->albums, i, A_SAID);
		const gchar *from = axis_db_result_get_text(work->albums, i, A_FROM);
		const gchar *to = axis_db_result_get_text(work->albums, i, A_TO);
		g_autofree gchar *href = g_strdup_printf("/music/albums/%s", axis_db_result_get_text(work->albums, i, A_ALBUM));
		g_autofree gchar *line_id = g_strdup_printf("rename-%s", axis_db_result_get_text(work->albums, i, A_ROW));
		HtmxTr *line = htmx_tr_new();
		HtmxTd *cell = htmx_td_new();

		htmx_element_set_id(HTMX_ELEMENT(line), line_id);
		ADD(cell, axis_web_browser_link(href, axis_db_result_get_text(work->albums, i, A_TITLE)));
		ADD(line, cell);
		cell = htmx_td_new();
		ADD(cell, axis_web_browser_badge(album_state(its, undo, !active), strcmp(its, "moved") == 0 ? "badge-succeeded" :
			strcmp(its, "part_moved") == 0 ? "badge-failed" : strcmp(its, "planned") == 0 ? "badge-queued" :
			strcmp(its, "put_back") == 0 || strcmp(its, "not_moved") == 0 ? "badge-cancelled" : "badge-running"));
		if (reason != NULL && axis_db_result_get_text(work->albums, i, A_REASON) != NULL)
			ADD(cell, axis_web_storage_text("help", reason));
		if (said != NULL) {
			HtmxP *what = htmx_p_new();

			ADD(what, text_node(said));
			ADD(cell, what);
		}
		if (axis_db_result_get_text(work->albums, i, A_WAITS_FOR) != NULL) {
			g_autofree gchar *waits = g_strdup_printf("It waits: %s", axis_db_result_get_text(work->albums, i, A_WAITS_FOR));

			ADD(cell, axis_web_storage_text("notice", waits));
		}
		if (strcmp(its, "part_moved") == 0)
			add_part(cell, work->parts, int_at(work->albums, i, A_ROW), int_at(work->albums, i, A_WAITS) != 0,
				axis_db_result_get_text(work->albums, i, A_WAITS_FOR) != NULL);
		ADD(line, cell);
		cell = htmx_td_new();
		ADD(cell, path_node(strcmp(its, "moved") == 0 ? to : from));
		if (strcmp(its, "moved") != 0 && strcmp(from, to) != 0) {
			ADD(cell, axis_music_web_tags_words(", to be "));
			ADD(cell, path_node(to));
		}
		ADD(line, cell);
		cell = htmx_td_new();
		if (!work->busy && int_at(work->albums, i, A_CAN) != 0 && int_at(work->run, 0, R_ALL) > 1) {
			AxisWebActionRow *one = axis_web_action_row_new(request);
			g_autofree gchar *path = g_strdup_printf("%s/undo?album=%s", here, axis_db_result_get_text(work->albums, i, A_ROW));

			axis_web_action_row_link(one, AXIS_WEB_ACTION_DANGER, path, "Undo this album");
			ADD(cell, axis_web_action_row_end(one));
		}
		ADD(line, cell);
		ADD(body, line);
	}
	ADD(table, body);
	ADD(content, table);
	if (int_at(work->run, 0, R_ALL) > ALBUMS_PAGE) {
		HtmxNode *pager = axis_web_pager_new(work->page, (guint)MIN((int_at(work->run, 0, R_ALL) + ALBUMS_PAGE - 1) / ALBUMS_PAGE,
			(gint64)AXIS_WEB_LIST_PAGE_MAX), run_href, work);

		if (pager != NULL)
			ADD(content, pager);
	}
	return axis_web_page_respond(request, title, HTMX_NODE(content));
}

static HtmxResponse *
handle_run(HtmxRequest *request, GHashTable *params, gpointer user_data)
{
	const gint64 id = number_of(params != NULL ? g_hash_table_lookup(params, "id") : NULL);
	RunWork *work;

	if (id == 0)
		return axis_web_error_respond(request, 404, "Not found", "There is nothing at this address.");
	work = g_new0(RunWork, 1);
	work->id = id;
	work->page = axis_web_list_page_asked(request);
	return axis_music_web_dispatch(user_data, request, page_run, page_done, work, run_work_free);
}

/* ── Its undo ───────────────────────────────────────────────────── */

typedef struct
{
	gint64             run;
	gint64             album;	/* music_move_album, or 0 */
	gboolean           confirm;	/* the post */
	gchar             *digest;
	gchar             *user;
	gint64             id;
	AxisMusicMoveUndo  undo;
	GError            *error;
} UndoWork;

static void
undo_work_free(gpointer data)
{
	UndoWork *work = data;

	g_free(work->digest);
	g_free(work->user);
	axis_music_move_undo_clear(&work->undo);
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
		(void)axis_music_move_undo_look(self, work->run, work->album, &work->undo, &work->error);
		return;
	}
	(void)axis_music_move_undo_confirm(self, work->run, work->album, work->digest, work->user, &work->id, &work->error);
	if (g_error_matches(work->error, AXIS_MUSIC_ERROR, AXIS_MUSIC_ERROR_IN_FLIGHT))
		work->id = active_run(self);
}

/* The files of an album that goes back, each with the path that it has and the one
 * that it gets; at most NAMES_MOST on the page (@named, and @unnamed beyond). */
static HtmxNode *
both_names(
	const AxisMusicMoveUndoAlbum *a,
	guint                        *named,
	guint                        *unnamed
){
	HtmxUl *list = htmx_ul_new();
	guint i;

	for (i = 0; i < a->things->len; i++) {
		const AxisMusicMoveThing *t = g_ptr_array_index(a->things, i);
		g_autofree gchar *now = axis_music_move_path(a->things, (gint)i, FALSE);
		g_autofree gchar *then = axis_music_move_path(a->things, (gint)i, TRUE);
		HtmxLi *item;

		if (axis_music_move_kind_is_folder(t->kind) || t->at != AXIS_MUSIC_MOVE_AT_FROM || strcmp(now, then) == 0)
			continue;
		if (*named >= NAMES_MOST) {
			++*unnamed;
			continue;
		}
		++*named;
		item = htmx_li_new();
		ADD(item, path_node(now));
		ADD(item, axis_music_web_tags_words(" becomes "));
		ADD(item, path_node(then));
		ADD(list, item);
	}
	return HTMX_NODE(list);
}

static HtmxResponse *
undo_done(
	AxisMusic   *self,
	HtmxRequest *request,
	gpointer     data
){
	UndoWork *work = data;
	const AxisMusicMoveUndo *undo = &work->undo;
	const gboolean read_only = axis_storage_is_read_only_mode(self->storage);
	const gchar *title = work->album > 0 ? "Undo this album?" : "Undo this run?";
	g_autoptr(HtmxDiv) content = NULL;
	g_autofree gchar *run = g_strdup_printf(RUNS "/%" ID, work->run);
	g_autofree gchar *made = g_strdup_printf(RUNS "/%" ID, work->id);
	AxisWebActionRow *row;
	HtmxNode *card;
	HtmxUl *list;
	guint left = 0;
	guint named = 0;
	guint unnamed = 0;
	guint i;

	if (g_error_matches(work->error, AXIS_MUSIC_ERROR, AXIS_MUSIC_ERROR_NOT_FOUND))
		return axis_web_error_respond(request, 404, "Not found", work->error->message);
	if (g_error_matches(work->error, AXIS_MUSIC_ERROR, AXIS_MUSIC_ERROR_EXPIRED))
		return axis_web_place_redirect(request, run, "undo-changed", NULL);
	if (g_error_matches(work->error, AXIS_MUSIC_ERROR, AXIS_MUSIC_ERROR_IN_FLIGHT) && work->id > 0)
		return axis_web_place_redirect(request, made, "rename-goes-on", NULL);
	if (work->error != NULL && work->error->domain == AXIS_MUSIC_ERROR)
		return axis_web_error_respond(request, 409, "Nothing is undone", work->error->message);
	if (work->error != NULL)
		return axis_web_internal_error(request, work->error);
	if (work->confirm) {
		axis_web_storage_audit(request, "Rename albums: undo %" ID " of run %" ID " confirmed", work->id, work->run);
		return axis_web_place_redirect(request, made, "undo-started", NULL);
	}
	content = htmx_div_new();
	ADD(content, heading(1, title));
	card = axis_web_storage_card("What happens");
	htmx_element_add_class(HTMX_ELEMENT(card), "tag-run");
	if (undo->can > 0) {
		g_autofree gchar *files = axis_music_web_tags_counted(undo->files, "file", "files");
		g_autofree gchar *albums = axis_music_web_tags_counted(undo->can, "album", "albums");
		g_autofree gchar *text = g_strdup_printf("Axis gives %s of %s the old name and the old folder back. It changes nothing in "
			"a file, so tags that were written since stay.", files, albums);

		ADD(card, axis_web_storage_text(NULL, text));
		ADD(card, axis_web_storage_text(NULL, "A file that was put into an album's folder since goes with the folder. A folder that "
			"the run made is removed if nothing is left in it. When an old name is taken by then, the album keeps its new "
			"names."));
		ADD(card, axis_web_storage_text("notice notice-warning", "Players that keep playlists by file path lose these songs from "
			"them again."));
	} else {
		ADD(card, axis_web_storage_text("notice", "Nothing here can go back."));
	}
	list = htmx_ul_new();
	for (i = 0; i < undo->albums->len && i < ALBUMS_PAGE; i++) {
		const AxisMusicMoveUndoAlbum *a = g_ptr_array_index(undo->albums, i);
		HtmxLi *item = htmx_li_new();
		HtmxSpan *name = htmx_span_new();
		guint k;

		htmx_node_set_text_content(HTMX_NODE(name), a->title);
		ADD(item, name);
		ADD(item, axis_music_web_tags_words(a->code != NULL ? " stays: " : ": "));
		if (a->code != NULL) {
			ADD(item, axis_music_web_tags_words(axis_music_move_reason_text(a->code)));
		} else {
			ADD(item, path_node(a->folder_from));
			if (strcmp(a->folder_from, a->folder_to) != 0) {
				ADD(item, axis_music_web_tags_words(" becomes "));
				ADD(item, path_node(a->folder_to));
			}
		}
		if (a->code == NULL)
			ADD(item, both_names(a, &named, &unnamed));
		ADD(list, item);
		for (k = 0; k < a->left->len; k++)
			left++;
	}
	ADD(card, list);
	if (unnamed > 0) {
		g_autofree gchar *more = g_strdup_printf("And %u more files.", unnamed);

		ADD(card, axis_web_storage_text(NULL, more));
	}
	if (undo->albums->len > ALBUMS_PAGE) {
		g_autofree gchar *more = g_strdup_printf("And %u more albums.", undo->albums->len - ALBUMS_PAGE);

		ADD(card, axis_web_storage_text(NULL, more));
	}
	ADD(content, card);
	if (left > 0) {
		guint shown = 0;

		card = axis_web_storage_card("Files that keep their names");
		htmx_element_add_class(HTMX_ELEMENT(card), "tag-run");
		ADD(card, axis_web_storage_text(NULL, "These are not where the run left them, or not in your library any more. One that is "
			"still in the album's folder goes with the folder."));
		list = htmx_ul_new();
		for (i = 0; i < undo->albums->len; i++) {
			const AxisMusicMoveUndoAlbum *a = g_ptr_array_index(undo->albums, i);
			guint k;

			for (k = 0; k < a->left->len && shown < LEFT_MOST; k++, shown++) {
				HtmxLi *item = htmx_li_new();

				ADD(item, path_node(g_ptr_array_index(a->left, k)));
				ADD(list, item);
			}
		}
		ADD(card, list);
		if (left > LEFT_MOST) {
			g_autofree gchar *more = g_strdup_printf("And %u more.", left - LEFT_MOST);

			ADD(card, axis_web_storage_text(NULL, more));
		}
		ADD(content, card);
	}
	if (read_only)
		ADD(content, axis_web_storage_text("notice", "Read-only storage is on, so Axis renames nothing, and you cannot confirm an "
			"undo now."));
	row = axis_web_action_row_new(request);
	axis_web_action_row_link(row, AXIS_WEB_ACTION_PLAIN, run, "Keep the new names");
	if (undo->can > 0 && !read_only) {
		g_autofree gchar *path = g_strconcat(run, "/undo", NULL);
		HtmxNode *form = axis_web_action_row_post(row, AXIS_WEB_ACTION_DANGER, path, work->album > 0 ? "Undo this album" :
			"Undo this run");

		ADD(form, axis_web_auth_hidden("digest", undo->digest));
		if (work->album > 0) {
			g_autofree gchar *album = g_strdup_printf("%" ID, work->album);

			ADD(form, axis_web_auth_hidden("album", album));
		}
	}
	ADD(content, axis_web_action_row_end(row));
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
	UndoWork *work;

	if (id == 0 || (album != NULL && number_of(album) == 0))
		return axis_web_error_respond(request, 404, "Not found", "There is nothing at this address.");
	if (confirm && (digest == NULL || digest[0] == '\0' || !g_str_is_ascii(digest)))
		return axis_web_error_respond(request, 400, "Nothing is undone", "Open the undo's page again, and confirm it there.");
	work = g_new0(UndoWork, 1);
	work->run = id;
	work->album = album != NULL ? number_of(album) : 0;
	work->confirm = confirm;
	work->digest = g_strdup(digest);
	work->user = user_of(request);
	return axis_music_web_dispatch(self, request, undo_run, undo_done, work, undo_work_free);
}

static HtmxResponse *
handle_undo_page(HtmxRequest *request, GHashTable *params, gpointer user_data)
{
	return open_undo(request, params, user_data, FALSE);
}

static HtmxResponse *
handle_undo(HtmxRequest *request, GHashTable *params, gpointer user_data)
{
	return open_undo(request, params, user_data, TRUE);
}

/* ── The notice ─────────────────────────────────────────────────── */

/* The albums that are in between: for as long as Axis looks for a way to put
 * them right, and for as long as it keeps the memory of a file that is gone;
 * until the album is renamed again, whole, with every file of it.  One notice for each, which names its
 * folder and the first of its files. */
static gboolean
part_source(
	const AxisAttentionReading  *reading,
	GPtrArray                   *items,
	gpointer                     user_data,
	GError                     **error
){
	AxisMusic *self = user_data;
	g_autoptr(GPtrArray) parts = NULL;
	guint i;

	if (self->pool == NULL || axis_music_provider(self) == NULL)
		return TRUE;
	if (!axis_library_renames_list(self->pool, NULL, reading->deadline_ms, "a.id IN (SELECT a.id FROM music_move_album a"
	        " WHERE a.state = 'part_moved' AND (" AXIS_LIBRARY_RENAMES_LEFT " OR (a.ended_at > now() - interval '"
	        G_STRINGIFY(AXIS_LIBRARY_RETENTION_DAYS) " days' AND NOT " AXIS_LIBRARY_RENAMES_PAST ")) ORDER BY a.id DESC LIMIT 20)", &parts, error))
		return FALSE;
	for (i = 0; i < parts->len; i++) {
		const AxisLibraryRename *part = g_ptr_array_index(parts, parts->len - 1 - i);
		g_autofree gchar *row = g_strdup_printf("%" ID, part->move_album);
		g_autofree gchar *href = g_strdup_printf(RUNS "/%" ID "#rename-%" ID, part->run, part->move_album);
		g_autofree gchar *where = axis_library_renames_text(part, 3, FALSE);
		g_autofree gchar *tail = g_strdup_printf(" only in part: %s", where);
		AxisAttentionItem *item = axis_attention_item_new("music.rename_part", row, AXIS_ATTENTION_WAITING, 1,
			part->move_album);

		axis_attention_item_say(item, "Axis renamed ", part->title, tail);
		axis_attention_item_link(item, href, "Open the run");
		g_ptr_array_add(items, item);
	}
	return TRUE;
}

void
axis_music_web_move_run_register(
	AxisMusic *self,
	AxisWeb   *web
){
	axis_web_add_attention_source(web, "the runs of Rename albums", part_source, self);
	axis_web_route_full(web, HTMX_METHOD_GET, SWITCH_PAGE, AXIS_WEB_ROUTE_ADMIN, handle_switch_page, self);
	axis_web_route_full(web, HTMX_METHOD_POST, SWITCH_PAGE, AXIS_WEB_ROUTE_ADMIN, handle_switch, self);
	axis_web_route_full(web, HTMX_METHOD_POST, PLANS "/:id/run", AXIS_WEB_ROUTE_ADMIN, handle_confirm, self);
	axis_web_route_full(web, HTMX_METHOD_GET, RUNS "/:id", AXIS_WEB_ROUTE_ADMIN, handle_run, self);
	axis_web_route_full(web, HTMX_METHOD_POST, RUNS "/:id/stop", AXIS_WEB_ROUTE_ADMIN, handle_stop, self);
	axis_web_route_full(web, HTMX_METHOD_GET, RUNS "/:id/undo", AXIS_WEB_ROUTE_ADMIN, handle_undo_page, self);
	axis_web_route_full(web, HTMX_METHOD_POST, RUNS "/:id/undo", AXIS_WEB_ROUTE_ADMIN, handle_undo, self);
}
