/*
 * axis-music-web-tags-batch.c - Tag plans: what a run would write of a plan of
 * many albums, by the fields a person ticks
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 *   GET  /music/tags/plans/:id            its card "What a run would write":
 *                                         ticks=yes says that the ticks are the
 *                                         person's, tick_<group>=yes each
 *   GET  /music/tags/plans/:id/changes    ten changes of a group of fields at a
 *                                         time (group=, show=, page=)
 *
 * (add-music-module, stage 6, task 8.5; design.md section 13, A plan of many
 * albums.)  One confirmation will cover at most AXIS_MUSIC_FIX_BULK_ALBUMS
 * albums, in the plan's order, so the numbers, the ticks and the examples are
 * of the first of these batches.  Nothing here writes a file, and nothing is
 * stored: the ticks are in the page's address, and go on to the page that
 * confirms (axis-music-web-tags-write.c).  An administrator's.
 */

#include "modules/music/axis-music-fix-private.h"

#include <string.h>

#include "library/axis-library-name.h"
#include "web/axis-web-action-row.h"
#include "web/axis-web-auth-private.h"
#include "web/axis-web-browser-private.h"
#include "web/axis-web-private.h"
#include "web/axis-web-storage-private.h"
#include "web/axis-web-table.h"
#include "web/axis-web-titles.h"

#define ADD axis_web_storage_add
#define ID  G_GINT64_FORMAT

#define EXAMPLES_PAGE 10
/* The most characters of a value that are read; axis_music_web_tags_value()
 * shows 300. */
#define VALUE_CHARS 301

/* A run's pace, and how often it reads a file it writes: the writer's copy and
 * its comparison read the original, the comparison and the read-back the new
 * file (section 13, The run's pace). */
#define RUN_BYTES_S (40 * 1000 * 1000)
#define RUN_PASSES  5

/* The actions of a change that a write makes. */
#define WRITES "c.action IN ('added', 'changed', 'style', 'removed')"

/* The albums that a run could write of the plan $1, numbered in its order;
 * $2: what a person keeps in every album now; $3: also one with a file that
 * Axis cannot write.  (The same albums as axis-music-fix-run.c takes.) */
#define CAN "WITH can AS (SELECT a.id, a.album_id, a.place, row_number() OVER (ORDER BY a.place) AS n" \
	" FROM music_tag_album a JOIN music_album m ON m.id = a.album_id" \
	" WHERE a.plan_id = $1::bigint AND a.state = 'planned' AND a.run_id IS NULL AND NOT m.tags_skipped AND " \
	AXIS_MUSIC_WEB_TAGS_CHANGES_SQL " AND NOT " AXIS_MUSIC_WEB_TAGS_UNSURE_SQL \
	" AND ($3::boolean OR NOT " AXIS_MUSIC_WEB_TAGS_LEFT_SQL ") AND " AXIS_MUSIC_WEB_TAGS_KEEP_SQL("$2") ")," \
	" batch AS (SELECT * FROM can WHERE n <= " G_STRINGIFY(AXIS_MUSIC_FIX_BULK_ALBUMS) ") "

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
int_at(
	AxisDbResult *result,
	guint         row,
	guint         column
){
	gint64 value = 0;

	return axis_db_result_get_int64(result, row, column, &value) ? value : 0;
}

/* ── What a run would write ─────────────────────────────────────── */

struct _AxisMusicWebBatch
{
	gint64        plan;
	gboolean      own;	/* the ticks are the person's, not the default */
	guint         ticks;	/* bit 1 << AxisMusicFixGroup */
	gboolean      undoes;	/* the plan is an undo by the values */
	gboolean      partial;	/* also an album with a file that Axis cannot write */
	gint64        left;	/* those files */
	gint64        can;	/* the albums that a run could write, in all batches */
	AxisDbResult *groups;	/* what it changes, by group */
	AxisMusicFixBatch fix;	/* with these ticks: what one yes covers */
	guint         share;	/* percent */
	AxisDbResult *names;	/* (nullable) the albums, or the files of the one */
	AxisDbResult *lefts;	/* (nullable) the files that stay, and why */
	AxisDbResult *old;	/* (nullable) the old tags of the files that are written */
	AxisDbResult *reasons;	/* (nullable) of a plan of many: the files left in all of it, by reason */
};

/* The columns of AxisMusicWebBatch.groups. */
enum { G_NAME, G_FILES, G_ADDED, G_CHANGED, G_STYLE, G_REMOVED, G_TYPED };

AxisMusicWebBatch *
axis_music_web_batch_new(
	HtmxRequest *request,
	gint64       plan
){
	AxisMusicWebBatch *batch = g_new0(AxisMusicWebBatch, 1);
	guint i;

	batch->plan = plan;
	batch->own = g_strcmp0(htmx_request_get_query_param(request, "ticks"), "yes") == 0;
	for (i = 0; batch->own && i < AXIS_MUSIC_FIX_N_GROUPS; i++) {
		g_autofree gchar *name = g_strdup_printf("tick_%s", axis_music_fix_group_name(i));

		if (g_strcmp0(htmx_request_get_query_param(request, name), "yes") == 0)
			batch->ticks |= 1u << i;
	}
	return batch;
}

void
axis_music_web_batch_free(AxisMusicWebBatch *batch)
{
	g_clear_pointer(&batch->groups, axis_db_result_free);
	g_clear_pointer(&batch->names, axis_db_result_free);
	g_clear_pointer(&batch->lefts, axis_db_result_free);
	g_clear_pointer(&batch->old, axis_db_result_free);
	g_clear_pointer(&batch->reasons, axis_db_result_free);
	axis_music_fix_batch_clear(&batch->fix);
	g_free(batch);
}

gchar *
axis_music_web_batch_query(const AxisMusicWebBatch *batch)
{
	GString *query = g_string_new(NULL);
	guint i;

	if (batch == NULL || !batch->own)
		return g_string_free(query, FALSE);
	g_string_append(query, "&ticks=yes");
	for (i = 0; i < AXIS_MUSIC_FIX_N_GROUPS; i++) {
		if ((batch->ticks & (1u << i)) != 0)
			g_string_append_printf(query, "&tick_%s=yes", axis_music_fix_group_name(i));
	}
	return g_string_free(query, FALSE);
}

/* The row of @group in the changes, or -1. */
static gint
row_of(
	const AxisMusicWebBatch *batch,
	guint                    group
){
	guint i;

	for (i = 0; i < axis_db_result_get_n_rows(batch->groups); i++) {
		if (strcmp(axis_db_result_get_text(batch->groups, i, G_NAME), axis_music_fix_group_name(group)) == 0)
			return (gint)i;
	}
	return -1;
}

gboolean
axis_music_web_batch_load(
	AxisMusic          *self,
	AxisMusicWebBatch  *batch,
	GError            **error
){
	g_autoptr(AxisDbResult) can = NULL;
	g_autoptr(AxisDbResult) undoes = NULL;
	AxisMusicFixAsk ask = { 0, FALSE, FALSE, -1, -1 };
	g_autofree gchar *id = g_strdup_printf("%" ID, batch->plan);
	g_autofree gchar *every = axis_music_fix_tags_keep_array(self);
	const gchar *params[3] = { id, every, batch->partial ? "true" : "false" };
	guint i;

	batch->share = axis_music_fix_tags_room_share(self);
	if (!axis_db_pool_exec(self->pool, "SELECT 1 FROM music_tag_plan WHERE id = $1::bigint AND undoes IS NOT NULL", 1, params,
	        &undoes, error))
		return FALSE;
	batch->undoes = axis_db_result_get_n_rows(undoes) > 0;
	/* (typed: it replaces or removes what a person may have typed, which is
	 * anything but MusicBrainz's ids.) */
	if (!axis_db_pool_exec(self->pool, CAN "SELECT count(*), (SELECT count(*) FROM batch b JOIN"
	        " music_tag_file f ON f.tag_album_id = b.id WHERE f.verdict = 'left') FROM can", 3, params, &can, error) ||
	    !axis_db_pool_exec(self->pool, CAN "SELECT x.field_group, count(*), count(*) FILTER (WHERE x.added),"
	        " count(*) FILTER (WHERE x.changed), count(*) FILTER (WHERE x.style), count(*) FILTER (WHERE x.removed),"
	        " bool_or(x.typed)::integer FROM (SELECT c.tag_file_id, c.field_group, bool_or(c.action = 'added') AS added,"
	        " bool_or(c.action = 'changed') AS changed, bool_or(c.action = 'style') AS style,"
	        " bool_or(c.action = 'removed') AS removed, bool_or(c.action = 'removed' OR (c.action <> 'added'"
	        "  AND c.field NOT IN ('release_id', 'group_id', 'recording_id', 'release_track_id', 'artist_id',"
	        "  'album_artist_id'))) AS typed FROM batch b JOIN music_tag_file f ON f.tag_album_id = b.id"
	        " JOIN music_tag_change c ON c.tag_file_id = f.id WHERE f.verdict = 'changes' AND " WRITES
	        " GROUP BY c.tag_file_id, c.field_group) x GROUP BY x.field_group", 3, params, &batch->groups, error))
		return FALSE;
	batch->can = int_at(can, 0, 0);
	batch->left = int_at(can, 0, 1);
	for (i = 0; i < AXIS_MUSIC_FIX_N_GROUPS; i++) {
		const gint row = row_of(batch, i);

		/* (An undo is of all that the run wrote.) */
		if (!batch->own && row >= 0 && (batch->undoes || int_at(batch->groups, (guint)row, G_TYPED) == 0))
			batch->ticks |= 1u << i;
	}
	axis_music_web_batch_ask(batch, &ask);
	return axis_music_fix_batch(self, batch->plan, &ask, &batch->fix, error);
}

#define NAMES_MOST 500

gboolean
axis_music_web_batch_names(
	AxisMusic          *self,
	AxisMusicWebBatch  *batch,
	gint64              album,
	GError            **error
){
	g_autofree gchar *groups = axis_music_fix_group_array(batch->ticks);
	g_autofree gchar *plan = g_strdup_printf("%" ID, batch->plan);
	const gchar *params[2] = { batch->fix.ids, groups };
	const gchar *of[1] = { plan };

	if (!axis_db_pool_exec(self->pool, "SELECT count(*) FILTER (WHERE f.id3v1), count(*) FILTER (WHERE f.apev2),"
	        " count(*) FILTER (WHERE f.apev2_keys <> '{}'), count(*) FILTER (WHERE f.id3_version = '2.4')"
	        " FROM music_tag_file f WHERE f.tag_album_id = ANY ($1::bigint[]) AND f.verdict = 'changes' AND EXISTS (SELECT 1"
	        " FROM music_tag_change c WHERE c.tag_file_id = f.id AND " WRITES " AND c.field_group = ANY ($2::text[]))", 2,
	        params, &batch->old, error))
		return FALSE;
	/* (As the page of the comparison counts them.) */
	if (album <= 0 && !axis_db_pool_exec(self->pool, "SELECT f.reason, count(*), (sum(count(*)) OVER ())::bigint FROM"
	        " music_tag_album a JOIN music_album m ON m.id = a.album_id JOIN music_tag_file f ON f.tag_album_id = a.id"
	        " WHERE a.plan_id = $1::bigint AND NOT m.tags_skipped AND f.verdict = 'left' GROUP BY f.reason"
	        " ORDER BY count(*) DESC, f.reason", 1, of, &batch->reasons, error))
		return FALSE;
	return axis_db_pool_exec(self->pool, album > 0 ?
			"SELECT NULL, f.rel_path, 1 FROM music_tag_file f WHERE f.tag_album_id = ANY ($1::bigint[])"
			" AND f.verdict = 'changes' AND EXISTS (SELECT 1 FROM music_tag_change c WHERE c.tag_file_id = f.id AND " WRITES
			" AND c.field_group = ANY ($2::text[])) ORDER BY f.rel_path LIMIT " G_STRINGIFY(NAMES_MOST) :
			"SELECT a.album_id, t.title, count(*) FROM music_tag_album a JOIN music_tag_file f ON f.tag_album_id = a.id"
			" JOIN music_album m ON m.id = a.album_id JOIN meta_title t ON t.id = m.title_id WHERE a.id = ANY ($1::bigint[])"
			" AND f.verdict = 'changes' AND EXISTS (SELECT 1 FROM music_tag_change c WHERE c.tag_file_id = f.id AND " WRITES
			" AND c.field_group = ANY ($2::text[])) GROUP BY a.id, t.title ORDER BY a.place", 2, params, &batch->names,
			error) &&
		axis_db_pool_exec(self->pool, "SELECT f.rel_path, f.reason FROM music_tag_file f WHERE f.tag_album_id = ANY"
			" ($1::bigint[]) AND f.verdict = 'left' ORDER BY f.rel_path LIMIT " G_STRINGIFY(NAMES_MOST), 1, params,
			&batch->lefts, error);
}

const gchar *
axis_music_web_batch_no_room(const AxisMusicWebBatch *batch)
{
	return batch->fix.albums > 0 && batch->fix.fits + batch->fix.waits == 0 ? AXIS_MUSIC_FIX_NO_ROOM : NULL;
}

/* "about 20 minutes", at a run's pace. */
static gchar *
run_time(gint64 bytes)
{
	const gint64 minutes = (gint64)((gdouble)bytes * RUN_PASSES / RUN_BYTES_S / 60 + 0.5);

	if (minutes < 1)
		return g_strdup("less than a minute");
	if (minutes < 90)
		return g_strdup_printf("about %" ID " %s", minutes, minutes == 1 ? "minute" : "minutes");
	return g_strdup_printf("about %" ID " hours", (minutes + 30) / 60);
}

/* What a disk has room for now, what waits until originals are removed there,
 * and what never fits. */
static HtmxNode *
disk_item(
	guint                   share,
	const AxisMusicFixDisk *disk
){
	g_autofree gchar *bytes = axis_web_browser_format_size((guint64)disk->bytes);
	g_autofree gchar *most = axis_web_browser_format_size(disk->most);
	g_autofree gchar *held = axis_web_browser_format_size(disk->held);
	g_autofree gchar *fit = axis_web_browser_format_size((guint64)disk->fit_bytes);
	const guint left = disk->albums - disk->fits - disk->waits;
	g_autoptr(GString) text = g_string_new(NULL);

	if (disk->volume == 0) {
		g_string_append_printf(text, "On no disk that Axis knows, or on more than one: %s in %u %s. Axis leaves %s as %s.",
			bytes, disk->albums, disk->albums == 1 ? "album" : "albums", disk->albums == 1 ? "it" : "them",
			disk->albums == 1 ? "it is" : "they are");
		return HTMX_NODE(htmx_li_new_with_text(text->str));
	}
	g_string_append_printf(text, "%s: %s to write. ", disk->name, bytes);
	if (!disk->online) {
		g_string_append(text, "This disk is not there now. A run waits for it until you select Stop writing.");
	} else if (!disk->known) {
		g_string_append(text, "Axis does not know its free room now.");
	} else {
		g_string_append_printf(text, "Fix tags may keep originals of at most %s there (%u%% of the room beyond what imports "
			"leave free)", most, share);
		if (disk->held > 0)
			g_string_append_printf(text, ", and it holds %s of earlier runs", held);
		g_string_append_c(text, '.');
		if (left == disk->albums && disk->albums == 1)
			g_string_append(text, " This album does not fit, and Axis would not write it.");
		else if (left == disk->albums)
			g_string_append(text, " None of these albums fits, and Axis would write none of them.");
		else if (disk->fits < disk->albums) {
			if (disk->fits > 0)
				g_string_append_printf(text, " That is room for %u of the %u albums now, %s.", disk->fits, disk->albums, fit);
			if (disk->waits > 0)
				g_string_append_printf(text, " %u %s until Axis removes originals that it kept.", disk->waits,
					disk->waits == 1 ? "waits" : "wait");
			if (left > 0)
				g_string_append_printf(text, " %u %s not fit, and Axis leaves %s.", left, left == 1 ? "does" : "do",
					left == 1 ? "it as it is" : "them as they are");
		}
	}
	return HTMX_NODE(htmx_li_new_with_text(text->str));
}

/* The fields, each with its tick, its counts and its examples. */
static HtmxNode *
ticks_form(const AxisMusicWebBatch *batch)
{
	static const AxisWebColumn columns[] = {
		{ "Field", AXIS_WEB_COL_NAME },
		{ "Added", AXIS_WEB_COL_COUNT },
		{ "Changed", AXIS_WEB_COL_COUNT },
		{ "In style only", AXIS_WEB_COL_COUNT },
		{ "Removed", AXIS_WEB_COL_COUNT },
		{ "Examples", AXIS_WEB_COL_ACTIONS },
		{ NULL, 0 }
	};
	g_autofree gchar *path = g_strdup_printf("/music/tags/plans/%" ID, batch->plan);
	g_autofree gchar *action = g_strconcat(path, "#run", NULL);
	HtmxForm *form = htmx_form_new();
	HtmxNode *table = axis_web_table_new("music-tag-ticks", columns);
	HtmxTbody *body = htmx_tbody_new();
	AxisWebActionRow *buttons = axis_web_action_row_new(NULL);
	guint i;

	/* (A GET: it only counts again.) */
	htmx_element_add_class(HTMX_ELEMENT(form), "tag-ticks");
	htmx_element_set_attribute(HTMX_ELEMENT(form), "action", action);
	htmx_element_set_attribute(HTMX_ELEMENT(form), "method", "get");
	ADD(form, axis_web_auth_hidden("ticks", "yes"));
	for (i = 0; i < AXIS_MUSIC_FIX_N_GROUPS; i++) {
		const gint at = row_of(batch, i);
		g_autofree gchar *name = g_strdup_printf("tick_%s", axis_music_fix_group_name(i));
		g_autofree gchar *id = g_strdup_printf("tick-%s", axis_music_fix_group_name(i));
		g_autofree gchar *examples = g_strdup_printf("%s/changes?group=%s", path, axis_music_fix_group_name(i));
		HtmxTr *row;
		HtmxTd *cell;
		HtmxDiv *choice;
		HtmxInput *box;
		HtmxLabel *label;
		AxisWebActionRow *actions;
		guint c;

		if (at < 0)
			continue;
		row = htmx_tr_new();
		cell = htmx_td_new();
		choice = htmx_div_new();
		box = htmx_input_new(HTMX_INPUT_CHECKBOX);
		label = htmx_label_new_for(id);
		htmx_element_add_class(HTMX_ELEMENT(choice), "field-check");
		htmx_element_set_id(HTMX_ELEMENT(box), id);
		htmx_input_set_name(box, name);
		htmx_input_set_value(box, "yes");
		if ((batch->ticks & (1u << i)) != 0)
			htmx_element_set_attribute(HTMX_ELEMENT(box), "checked", "checked");
		htmx_node_set_text_content(HTMX_NODE(label), axis_music_fix_group_label(i));
		ADD(choice, box);
		ADD(choice, label);
		ADD(cell, choice);
		ADD(row, cell);
		for (c = G_ADDED; c <= G_REMOVED; c++) {
			g_autofree gchar *count = axis_web_format_count((guint64)int_at(batch->groups, (guint)at, c));

			ADD(row, htmx_td_new_with_text(count));
		}
		cell = htmx_td_new();
		actions = axis_web_action_row_new(NULL);
		axis_web_action_row_link(actions, AXIS_WEB_ACTION_PLAIN, examples, "Show 10 changes");
		ADD(cell, axis_web_action_row_end(actions));
		ADD(row, cell);
		ADD(body, row);
	}
	ADD(table, body);
	ADD(form, table);
	axis_web_action_row_add(buttons, AXIS_WEB_ACTION_PLAIN, axis_web_auth_button("Count with these ticks", NULL));
	if (batch->own)
		axis_web_action_row_link(buttons, AXIS_WEB_ACTION_PLAIN, action, "Use Axis's ticks");
	ADD(form, axis_web_action_row_end(buttons));
	return HTMX_NODE(form);
}

/* What stays as it is in every file, though it would change. */
static gchar *
unticked_text(const AxisMusicWebBatch *batch)
{
	GString *out = g_string_new(NULL);
	guint i;

	for (i = 0; i < AXIS_MUSIC_FIX_N_GROUPS; i++) {
		const gint at = row_of(batch, i);

		if (at >= 0 && (batch->ticks & (1u << i)) == 0) {
			g_autofree gchar *files = axis_music_web_tags_counted(int_at(batch->groups, (guint)at, G_FILES), "file", "files");

			g_string_append_printf(out, "%s%s (it would change in %s)", out->len > 0 ? ", " : "", axis_music_fix_group_label(i),
				files);
		}
	}
	return g_string_free(out, FALSE);
}

HtmxNode *
axis_music_web_fix_disks(
	const AxisMusicFixBatch *fix,
	guint                    share
){
	HtmxUl *list;
	guint i;

	if (fix->disks == NULL || fix->disks->len == 0)
		return NULL;
	list = htmx_ul_new();
	for (i = 0; i < fix->disks->len; i++)
		ADD(list, disk_item(share, g_ptr_array_index(fix->disks, i)));
	return HTMX_NODE(list);
}

static void
add_disks(
	const AxisMusicWebBatch *batch,
	HtmxNode                *card
){
	HtmxNode *list = axis_music_web_fix_disks(&batch->fix, batch->share);

	if (list != NULL)
		ADD(card, list);
}

void
axis_music_web_batch_whole(
	AxisMusicWebBatch *batch,
	gboolean           partial
){
	batch->own = TRUE;
	batch->partial = partial;
	batch->ticks = (1u << AXIS_MUSIC_FIX_N_GROUPS) - 1;
}

void
axis_music_web_batch_ask(
	const AxisMusicWebBatch *batch,
	AxisMusicFixAsk         *ask
){
	ask->groups = batch->ticks;
	ask->partial = batch->partial;
}

/* A list that a person opens, with @summary. */
static HtmxUl *
folded(
	HtmxNode    *card,
	const gchar *summary
){
	HtmxDetails *details = htmx_details_new();
	HtmxSummary *head = htmx_summary_new();
	HtmxUl *list = htmx_ul_new();

	htmx_element_add_class(HTMX_ELEMENT(details), "tag-names");
	htmx_node_set_text_content(HTMX_NODE(head), summary);
	ADD(details, head);
	ADD(details, list);
	ADD(card, details);
	return list;
}

static void
add_more(
	HtmxUl *list,
	gint64  all,
	guint   shown
){
	g_autofree gchar *more = NULL;

	if (all <= (gint64)shown)
		return;
	more = g_strdup_printf("%" ID " more", all - (gint64)shown);
	ADD(list, htmx_li_new_with_text(more));
}

/* The files that stay as they are, each with its reason: open, since they are
 * what a player may show apart. */
static void
add_lefts(
	const AxisMusicWebBatch *batch,
	HtmxNode                *card
){
	HtmxUl *list = htmx_ul_new();
	guint i;

	for (i = 0; batch->lefts != NULL && i < axis_db_result_get_n_rows(batch->lefts); i++) {
		g_autofree gchar *name = axis_library_name_display(axis_db_result_get_text(batch->lefts, i, 0));
		const gchar *why = axis_music_fix_file_reason_words(axis_db_result_get_text(batch->lefts, i, 1));
		g_autofree gchar *text = g_strdup_printf("%s: %s.", name, why != NULL ? why : "Axis cannot write it");

		ADD(list, htmx_li_new_with_text(text));
	}
	add_more(list, batch->left, i);
	ADD(card, list);
}

/* The files that Axis cannot write in all of a comparison of many albums, by
 * reason.  (No album with one is in the run.) */
static void
add_reasons(
	const AxisMusicWebBatch *batch,
	HtmxNode                *card
){
	g_autofree gchar *files = NULL;
	g_autofree gchar *said = NULL;
	HtmxUl *list;
	guint i;

	if (batch->partial || batch->reasons == NULL || axis_db_result_get_n_rows(batch->reasons) == 0)
		return;
	files = axis_music_web_tags_counted(int_at(batch->reasons, 0, 2), "file", "files");
	said = g_strdup_printf("Axis cannot write %s of this comparison. This run leaves each album with such a file as it is, "
		"whole:", files);
	ADD(card, axis_web_storage_text(NULL, said));
	list = htmx_ul_new();
	for (i = 0; i < axis_db_result_get_n_rows(batch->reasons); i++) {
		const gchar *why = axis_music_fix_file_reason_words(axis_db_result_get_text(batch->reasons, i, 0));
		g_autofree gchar *count = axis_music_web_tags_counted(int_at(batch->reasons, i, 1), "file", "files");
		g_autofree gchar *text = g_strdup_printf("%s: ", why != NULL ? why : "Axis cannot write it");
		g_autofree gchar *href = g_strdup_printf("/music/tags/plans/%" ID "/left?reason=%s", batch->plan,
			axis_db_result_get_text(batch->reasons, i, 0));
		HtmxLi *item = htmx_li_new();

		ADD(item, axis_music_web_tags_words(text));
		ADD(item, axis_web_browser_link(href, count));
		ADD(list, item);
	}
	ADD(card, list);
}

/* The albums that a yes covers, or the files of the one; and those that wait
 * for a yes of their own. */
static void
add_names(
	const AxisMusicWebBatch *batch,
	HtmxNode                *card
){
	const gint64 rest = batch->can - AXIS_MUSIC_FIX_BULK_ALBUMS;
	gboolean one;
	HtmxUl *list;
	guint i;

	if (batch->names == NULL || axis_db_result_get_n_rows(batch->names) == 0)
		return;
	one = axis_db_result_get_text(batch->names, 0, 0) == NULL;
	list = folded(card, one ? "Show the files" : "Show the albums");
	for (i = 0; i < axis_db_result_get_n_rows(batch->names); i++) {
		const gchar *text = axis_db_result_get_text(batch->names, i, 1);
		HtmxLi *item = htmx_li_new();

		if (one) {
			g_autofree gchar *name = axis_library_name_display(text);

			ADD(item, axis_music_web_tags_words(name));
		} else {
			g_autofree gchar *href = g_strdup_printf("/music/tags/albums/%s", axis_db_result_get_text(batch->names, i, 0));
			g_autofree gchar *files = axis_music_web_tags_counted(int_at(batch->names, i, 2), "file", "files");
			g_autofree gchar *count = g_strdup_printf(": %s", files);

			ADD(item, axis_web_browser_link(href, text));
			ADD(item, axis_music_web_tags_words(count));
		}
		ADD(list, item);
	}
	add_more(list, one ? (gint64)batch->fix.files : (gint64)batch->fix.albums, i);
	if (rest > 0) {
		g_autofree gchar *albums = axis_music_web_tags_counted(rest, "more album needs", "more albums need");
		g_autofree gchar *said = g_strdup_printf("%s another confirmation: one covers at most "
			G_STRINGIFY(AXIS_MUSIC_FIX_BULK_ALBUMS) ".", albums);

		ADD(card, axis_web_storage_text(NULL, said));
	}
}

void
axis_music_web_batch_outcome(
	const AxisMusicWebBatch *batch,
	HtmxNode                *card
){
	static const struct
	{
		guint        column;
		const gchar *words;
	} parts[] = { { G_ADDED, "added" }, { G_CHANGED, "changed" }, { G_STYLE, "in style only" }, { G_REMOVED, "removed" } };
	g_autofree gchar *files = axis_music_web_tags_counted(batch->fix.files, "file", "files");
	g_autofree gchar *albums = axis_music_web_tags_counted(batch->fix.albums, "album", "albums");
	g_autofree gchar *bytes = axis_web_browser_format_size((guint64)batch->fix.bytes);
	g_autofree gchar *time = run_time(batch->fix.bytes);
	const guint written = batch->fix.fits + batch->fix.waits;
	g_autofree gchar *waits = batch->fix.waits == 0 ? g_strdup("") : g_strdup_printf(" There is room for %u of them now. The "
		"run waits with the others until Axis removes originals that it kept, which can take days, and no other run can start "
		"in that time.", batch->fix.fits);
	g_autofree gchar *said = written == batch->fix.albums ? g_strdup_printf("Axis writes the tags of %s of %s, %s: %s "
		"at 40 MB a second.%s These are the fields:", files, albums, bytes, time, waits) : g_strdup_printf("You confirm the "
		"tags of %s of %s, %s. There is room for only %u of these albums: Axis writes them in their order, and leaves each one "
		"that does not fit as it is.%s These are the fields:", files, albums, bytes, written, waits);
	g_autofree gchar *unticked = unticked_text(batch);
	HtmxUl *list = htmx_ul_new();
	guint i;
	guint k;

	ADD(card, axis_web_storage_text(NULL, said));
	for (i = 0; i < AXIS_MUSIC_FIX_N_GROUPS; i++) {
		const gint at = row_of(batch, i);
		g_autoptr(GString) item = NULL;
		g_autofree gchar *in = NULL;
		gboolean first = TRUE;

		if (at < 0 || (batch->ticks & (1u << i)) == 0)
			continue;
		in = axis_music_web_tags_counted(int_at(batch->groups, (guint)at, G_FILES), "file", "files");
		item = g_string_new(NULL);
		g_string_append_printf(item, "%s in %s (", axis_music_fix_group_label(i), in);
		for (k = 0; k < G_N_ELEMENTS(parts); k++) {
			const gint64 n = int_at(batch->groups, (guint)at, parts[k].column);

			if (n == 0)
				continue;
			g_string_append_printf(item, "%s%" ID " %s", first ? "" : ", ", n, parts[k].words);
			first = FALSE;
		}
		g_string_append_c(item, ')');
		ADD(list, htmx_li_new_with_text(item->str));
	}
	ADD(card, list);
	if (unticked[0] != '\0') {
		g_autofree gchar *kept = g_strdup_printf("Kept as they are, without a tick: %s.", unticked);

		ADD(card, axis_web_storage_text(NULL, kept));
	}
	if (batch->left > 0) {
		g_autofree gchar *left = axis_music_web_tags_counted(batch->left, "file stays", "files stay");
		g_autofree gchar *two = g_strdup_printf("%s as it is, because Axis cannot write it. A player may then show this album "
			"as two: one with the new tags, and one with the old.", left);
		g_autofree gchar *twos = g_strdup_printf("%s as they are, because Axis cannot write them. A player may then show this "
			"album as two: one with the new tags, and one with the old.", left);

		ADD(card, axis_web_storage_text("notice notice-warning", batch->left == 1 ? two : twos));
		add_lefts(batch, card);
	}
	add_reasons(batch, card);
	if (batch->old != NULL && axis_db_result_get_n_rows(batch->old) > 0)
		axis_music_web_tags_old(card, int_at(batch->old, 0, 0), int_at(batch->old, 0, 1), int_at(batch->old, 0, 2),
			int_at(batch->old, 0, 3));
	add_names(batch, card);
	add_disks(batch, card);
}

HtmxNode *
axis_music_web_batch_card(
	const AxisMusicWebBatch *batch,
	const gchar             *blocked
){
	HtmxNode *card = axis_web_storage_card("What a run would write");
	const gint64 batches = (batch->can + AXIS_MUSIC_FIX_BULK_ALBUMS - 1) / AXIS_MUSIC_FIX_BULK_ALBUMS;
	g_autofree gchar *unticked = NULL;

	htmx_element_set_id(HTMX_ELEMENT(card), "run");
	if (batch->can == 0) {
		ADD(card, axis_web_storage_text(NULL, "Nothing: no album here has a change that a run could write. The reasons are "
			"under Left as it is."));
		return card;
	}
	{
		g_autofree gchar *all = axis_music_web_tags_counted(batch->can, "album", "albums");
		g_autofree gchar *said = batches > 1 ? g_strdup_printf("A run could write %s. You confirm at most "
			G_STRINGIFY(AXIS_MUSIC_FIX_BULK_ALBUMS) " albums at a time, in the order of the list below, so that makes %" ID
			" batches. This is the first. The next one is offered, with numbers of its own, once this one is written.", all,
			batches) : g_strdup_printf("A run could write %s, in one batch.", all);

		ADD(card, axis_web_storage_text(NULL, said));
	}
	ADD(card, axis_web_storage_text("help", batch->undoes ? "A field without a tick stays as it is in every file. Axis ticks "
		"every field for you, since an undo is of all that the run wrote. Each number counts files." : "A field without a tick "
		"stays as it is in every file. Axis ticks a field for you only when it adds values that a file lacks, or changes "
		"MusicBrainz ids. Each number counts files."));
	ADD(card, ticks_form(batch));
	{
		g_autofree gchar *files = axis_music_web_tags_counted(batch->fix.files, "file", "files");
		g_autofree gchar *albums = axis_music_web_tags_counted(batch->fix.albums, "album", "albums");
		g_autofree gchar *bytes = axis_web_browser_format_size((guint64)batch->fix.bytes);
		g_autofree gchar *time = run_time(batch->fix.bytes);
		g_autofree gchar *said = batch->fix.files > 0 ? g_strdup_printf("With these ticks, a run would write %s of %s, %s: %s at "
			"40 MB a second.", files, albums, bytes, time) : g_strdup("With these ticks, a run would write nothing.");

		ADD(card, axis_web_storage_text(NULL, said));
	}
	unticked = unticked_text(batch);
	if (unticked[0] != '\0') {
		g_autofree gchar *said = g_strdup_printf("Kept as they are, without a tick: %s.", unticked);

		ADD(card, axis_web_storage_text(NULL, said));
	}
	add_disks(batch, card);
	if (blocked == NULL)
		blocked = axis_music_web_batch_no_room(batch);
	if (blocked != NULL) {
		ADD(card, axis_web_storage_text("notice", blocked));
	} else if (batch->fix.files > 0) {
		g_autoptr(GString) href = g_string_new(NULL);
		AxisWebActionRow *row = axis_web_action_row_new(NULL);
		guint i;

		/* (Axis's own ticks go along by name: what is confirmed is what this
		 * page counted.) */
		g_string_append_printf(href, "/music/tags/plans/%" ID "/write?ticks=yes", batch->plan);
		for (i = 0; i < AXIS_MUSIC_FIX_N_GROUPS; i++) {
			if ((batch->ticks & (1u << i)) != 0)
				g_string_append_printf(href, "&tick_%s=yes", axis_music_fix_group_name(i));
		}
		/* (Outlined until the owner decides: design.md section 13.) */
		axis_web_action_row_link(row, AXIS_WEB_ACTION_PLAIN, href->str, batch->undoes ? "Write the old values back" :
			"Write these tags");
		ADD(card, axis_web_action_row_end(row));
	}
	return card;
}

/* ── Show 10 changes ────────────────────────────────────────────── */

static const AxisMusicWebShow kinds[] = {
	{ "all", "All" },
	{ "added", "Added" },
	{ "changed", "Changed" },
	{ "style", "In style only" },
	{ "removed", "Removed" }
};

typedef struct
{
	gint64        plan;
	guint         group;
	guint         kind;
	guint         page;
	AxisDbResult *changes;
	GError       *error;
} ExamplesWork;

enum { E_ALBUM, E_TITLE, E_PATH, E_FIELD, E_KEY, E_ACTION, E_WHY, E_BEFORE, E_AFTER, E_UNREADABLE, E_TOTAL,
	E_AFTER_UNREADABLE };

static void
examples_work_free(gpointer data)
{
	ExamplesWork *work = data;

	g_clear_pointer(&work->changes, axis_db_result_free);
	g_clear_error(&work->error);
	g_free(work);
}

static void
examples_run(
	AxisMusic *self,
	gpointer   data
){
	ExamplesWork *work = data;
	g_autofree gchar *id = g_strdup_printf("%" ID, work->plan);
	g_autofree gchar *offset = g_strdup_printf("%u", (work->page - 1) * EXAMPLES_PAGE);
	g_autofree gchar *every = axis_music_fix_tags_keep_array(self);
	const gchar *params[6] = { id, every, "false", axis_music_fix_group_name(work->group), kinds[work->kind].word, offset };

	/* (Drawn across the albums: one of each, then a second of each.) */
	(void)axis_db_pool_exec(self->pool, CAN "SELECT x.album_id, t.title, x.rel_path, c.field, c.key, c.action, c.why,"
		" left(c.before, " G_STRINGIFY(VALUE_CHARS) "), left(c.after, " G_STRINGIFY(VALUE_CHARS) "), (c.before IS NULL"
		" AND c.before_bytes IS NOT NULL)::integer, x.total, (c.after IS NULL AND c.after_bytes IS NOT NULL)::integer FROM (SELECT b.album_id, b.place, f.rel_path, c.id,"
		" row_number() OVER (PARTITION BY b.id ORDER BY f.rel_path, c.id) AS turn, count(*) OVER () AS total"
		" FROM batch b JOIN music_tag_file f ON f.tag_album_id = b.id JOIN music_tag_change c ON c.tag_file_id = f.id"
		" WHERE f.verdict = 'changes' AND c.field_group = $4 AND " WRITES " AND $5::text IN ('all', c.action)"
		" ORDER BY turn, b.place LIMIT " G_STRINGIFY(EXAMPLES_PAGE) " OFFSET $6::bigint) x"
		" JOIN music_tag_change c ON c.id = x.id JOIN music_album m ON m.id = x.album_id JOIN meta_title t"
		" ON t.id = m.title_id ORDER BY x.turn, x.place", 6, params, &work->changes, &work->error);
}

static gchar *
examples_path(const ExamplesWork *work)
{
	return g_strdup_printf("/music/tags/plans/%" ID "/changes", work->plan);
}

static gchar *
examples_href(
	guint    page,
	gpointer data
){
	const ExamplesWork *work = data;

	return g_strdup_printf("/music/tags/plans/%" ID "/changes?show=%s&group=%s&page=%u", work->plan,
		kinds[work->kind].word, axis_music_fix_group_name(work->group), page);
}

static HtmxResponse *
examples_done(
	AxisMusic   *self,
	HtmxRequest *request,
	gpointer     data
){
	static const AxisWebColumn columns[] = {
		{ "File", AXIS_WEB_COL_NAME },
		{ "Field", AXIS_WEB_COL_WIDE },
		{ "Now", AXIS_WEB_COL_WIDE },
		{ "After", AXIS_WEB_COL_WIDE },
		{ "What Axis would do", AXIS_WEB_COL_WIDE },
		{ NULL, 0 }
	};
	ExamplesWork *work = data;
	g_autoptr(HtmxDiv) content = htmx_div_new();
	g_autofree gchar *title = g_strdup_printf("Changes of %s", axis_music_fix_group_label(work->group));
	g_autofree gchar *plan = g_strdup_printf("/music/tags/plans/%" ID "#run", work->plan);
	g_autofree gchar *path = examples_path(work);
	g_autofree gchar *more = g_strdup_printf("&group=%s", axis_music_fix_group_name(work->group));
	HtmxHeading *h1 = htmx_h1_new();
	HtmxP *back = htmx_p_new();
	HtmxNode *table;
	HtmxTbody *body;
	guint n;
	guint i;

	(void)self;
	htmx_node_set_text_content(HTMX_NODE(h1), title);
	ADD(content, h1);
	if (work->error != NULL) {
		g_object_unref(back);
		return axis_web_internal_error(request, work->error);
	}
	ADD(content, axis_web_page_intro("Changes that a run would write, one of each album before the second of any. "
		AXIS_MUSIC_WEB_READS_ONLY));
	ADD(back, axis_web_browser_link(plan, "Open the comparison"));
	ADD(content, back);
	ADD(content, axis_music_web_tags_shows(path, "Changes by what a write does", kinds, G_N_ELEMENTS(kinds),
		kinds[work->kind].word, more));
	n = axis_db_result_get_n_rows(work->changes);
	if (n == 0) {
		ADD(content, axis_web_storage_text("no-results", "No change here."));
		return axis_web_page_respond(request, title, HTMX_NODE(content));
	}
	table = axis_web_table_new("music-tag-examples", columns);
	body = htmx_tbody_new();
	for (i = 0; i < n; i++) {
		g_autofree gchar *href = g_strdup_printf("/music/tags/albums/%s", axis_db_result_get_text(work->changes, i, E_ALBUM));
		const gchar *field = axis_db_result_get_text(work->changes, i, E_FIELD);
		const gchar *words = axis_music_fix_field_words(field);
		const gchar *why = axis_music_fix_why_words(axis_db_result_get_text(work->changes, i, E_WHY));
		HtmxTr *row = htmx_tr_new();
		HtmxTd *cell = htmx_td_new();
		HtmxBdi *file = htmx_bdi_new();
		HtmxDiv *album = htmx_div_new();

		ADD(file, axis_web_breakable(axis_db_result_get_text(work->changes, i, E_PATH)));
		ADD(cell, file);
		ADD(album, axis_music_web_tags_words("Album: "));
		ADD(album, axis_web_browser_link(href, axis_db_result_get_text(work->changes, i, E_TITLE)));
		ADD(cell, album);
		ADD(row, cell);
		cell = htmx_td_new();
		ADD(cell, axis_music_web_tags_words(words != NULL ? words : field));
		ADD(cell, axis_music_web_tags_words(" "));
		ADD(cell, htmx_code_new_with_text(axis_db_result_get_text(work->changes, i, E_KEY)));
		ADD(row, cell);
		ADD(row, axis_music_web_tags_value(axis_db_result_get_text(work->changes, i, E_BEFORE), int_at(work->changes, i,
			E_UNREADABLE) != 0));
		ADD(row, axis_music_web_tags_value(axis_db_result_get_text(work->changes, i, E_AFTER), int_at(work->changes, i,
			E_AFTER_UNREADABLE) != 0));
		cell = htmx_td_new();
		ADD(cell, axis_music_web_tags_action(axis_db_result_get_text(work->changes, i, E_ACTION)));
		if (why != NULL) {
			g_autofree gchar *text = g_strdup_printf(" %s", why);

			ADD(cell, axis_music_web_tags_words(text));
		}
		ADD(row, cell);
		ADD(body, row);
	}
	ADD(table, body);
	ADD(content, table);
	if (int_at(work->changes, 0, E_TOTAL) > EXAMPLES_PAGE) {
		HtmxNode *pager = axis_web_pager_new(work->page, (guint)MIN((int_at(work->changes, 0, E_TOTAL) + EXAMPLES_PAGE - 1) /
			EXAMPLES_PAGE, (gint64)AXIS_WEB_LIST_PAGE_MAX), examples_href, work);

		if (pager != NULL)
			ADD(content, pager);
	}
	return axis_web_page_respond(request, title, HTMX_NODE(content));
}

static HtmxResponse *
handle_examples(HtmxRequest *request, GHashTable *params, gpointer user_data)
{
	const gchar *asked = htmx_request_get_query_param(request, "group");
	const gchar *show = htmx_request_get_query_param(request, "show");
	const gint64 id = number_of(params != NULL ? g_hash_table_lookup(params, "id") : NULL);
	ExamplesWork *work;
	guint group;
	guint i;

	for (group = 0; group < AXIS_MUSIC_FIX_N_GROUPS && g_strcmp0(asked, axis_music_fix_group_name(group)) != 0; group++)
		;
	if (id <= 0 || group == AXIS_MUSIC_FIX_N_GROUPS)
		return axis_web_error_respond(request, 404, "Not found", "There is nothing at this address.");
	work = g_new0(ExamplesWork, 1);
	work->plan = id;
	work->group = group;
	work->page = axis_web_list_page_asked(request);
	for (i = 0; i < G_N_ELEMENTS(kinds); i++) {
		if (g_strcmp0(show, kinds[i].word) == 0)
			work->kind = i;
	}
	return axis_music_web_dispatch(user_data, request, examples_run, examples_done, work, examples_work_free);
}

void
axis_music_web_tags_batch_register(
	AxisMusic *self,
	AxisWeb   *web
){
	axis_web_route_full(web, HTMX_METHOD_GET, "/music/tags/plans/:id/changes", AXIS_WEB_ROUTE_ADMIN, handle_examples, self);
}
