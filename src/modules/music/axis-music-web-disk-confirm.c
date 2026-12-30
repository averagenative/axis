/*
 * axis-music-web-disk-confirm.c - the ticked folders of Music on disk at once
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * (add-music-module, stage 4.)
 *
 *   POST /music/on-disk/confirm   the folders ticked on Music on disk
 *                                 (folder-<id>=<title id>; every=yes: every
 *                                 folder with a proposed album, but for those
 *                                 of here= that are not ticked): the page that
 *                                 says what becomes of each; then with
 *                                 confirm=yes the answers (administrators)
 *   POST /music/on-disk/confirm/ticks
 *                                 that page again with every folder that Axis
 *                                 is not sure of ticked (tick=all) or none
 *                                 (tick=none), and the other boxes as they
 *                                 were; stores nothing (administrators)
 *
 * Each folder is answered by axis_music_disk_answer(), as its own "Yes, it is
 * this album" is, so that a rule of one yes holds for each.  A folder's field
 * carries the album that the person saw: a folder that no longer waits with
 * that one album proposed is left out and named, never answered blind.
 *
 * It is done in the request, on a worker thread, not by a job: 300 folders of
 * 12 songs take about a second to compare and less to answer
 * (tests/test-web-music.c, /web/music/on-disk-many).
 */

#include "modules/music/axis-music-private.h"

#include <string.h>

#include "web/axis-web-action-row.h"
#include "web/axis-web-auth-private.h"
#include "web/axis-web-browser-private.h"
#include "web/axis-web-place.h"
#include "web/axis-web-private.h"
#include "web/axis-web-storage-private.h"
#include "web/axis-web-table.h"
#include "web/axis-web-titles.h"

#define ADD axis_web_storage_add

/* The folders that one page of the list shows, at most (here=). */
#define MAX_HERE  100
/* The folders left out that the list names; the rest are counted. */
#define MAX_NAMED 40

/* The folders that a confirmation page lists, at most: those it confirms, and
 * those of the page of the list that it left out. */
#define MAX_LISTED (AXIS_MUSIC_DISK_CONFIRM_MAX + MAX_HERE)

/* Why a folder was left out: the word in the list's address, and what the
 * list says. */
typedef enum
{
	LEFT_ANSWERED,
	LEFT_CHANGED,
	LEFT_GONE,
	LEFT_REFUSED,
	LEFT_FAILED
} Left;

static const struct
{
	const gchar *word;
	const gchar *text;
} lefts[] = {
	{ "answered", "it no longer waits for an answer" },
	{ "changed", "Axis no longer proposes the album that you confirmed" },
	{ "gone", "the folder is gone" },
	{ "refused", "it changed while Axis saved the answers" },
	{ "failed", "Axis could not save the answer. Try again" },
};

/* ── The form's fields ──────────────────────────────────────────── */

static gint64
id_of(const gchar *text)
{
	guint64 value = 0;

	if (text == NULL || text[0] == '\0' || strlen(text) > 18 || !g_ascii_string_to_unsigned(text, 10, 1, G_MAXINT64,
	        &value, NULL))
		return 0;
	return (gint64)value;
}

static gint64 *
id_new(gint64 id)
{
	gint64 *copy = g_new(gint64, 1);

	*copy = id;
	return copy;
}

gboolean
axis_music_web_disk_ticked(
	HtmxRequest  *request,
	GHashTable  **ticks
){
	GHashTable *fields = htmx_request_get_form_data(request);
	GHashTableIter iter;
	gpointer key;
	gpointer value;

	*ticks = g_hash_table_new_full(g_int64_hash, g_int64_equal, g_free, g_free);
	if (fields == NULL)
		return TRUE;
	g_hash_table_iter_init(&iter, fields);
	while (g_hash_table_iter_next(&iter, &key, &value)) {
		gint64 unit;
		gint64 title;

		if (!g_str_has_prefix(key, "folder-"))
			continue;
		unit = id_of((const gchar *)key + strlen("folder-"));
		title = id_of(value);
		if (unit == 0 || title == 0)
			return FALSE;
		g_hash_table_insert(*ticks, id_new(unit), id_new(title));
		if (g_hash_table_size(*ticks) > AXIS_MUSIC_DISK_CONFIRM_MAX)
			return FALSE;
	}
	return TRUE;
}

gboolean
axis_music_web_disk_ids(
	const gchar  *text,
	GArray      **ids
){
	g_auto(GStrv) parts = NULL;
	guint i;

	*ids = g_array_new(FALSE, FALSE, sizeof(gint64));
	if (text == NULL || text[0] == '\0')
		return TRUE;
	parts = g_strsplit(text, ",", MAX_HERE + 2);
	for (i = 0; parts[i] != NULL; i++) {
		const gint64 id = id_of(parts[i]);

		if (id == 0 || i >= MAX_HERE)
			return FALSE;
		g_array_append_val(*ids, id);
	}
	return TRUE;
}

/* The folders that a confirmation page listed (listed=), "<id>-<title id>"
 * each: %FALSE for anything else, or for more than such a page has. */
static gboolean
listed_read(
	const gchar  *text,
	GHashTable  **listed
){
	g_auto(GStrv) parts = NULL;
	guint i;

	*listed = g_hash_table_new_full(g_int64_hash, g_int64_equal, g_free, g_free);
	if (text == NULL || text[0] == '\0')
		return FALSE;
	parts = g_strsplit(text, ",", MAX_LISTED + 2);
	for (i = 0; parts[i] != NULL; i++) {
		gchar *dash = strchr(parts[i], '-');
		gint64 unit;
		gint64 title;

		if (dash == NULL || i >= MAX_LISTED)
			return FALSE;
		*dash = '\0';
		unit = id_of(parts[i]);
		title = id_of(dash + 1);
		if (unit == 0 || title == 0)
			return FALSE;
		g_hash_table_insert(*listed, id_new(unit), id_new(title));
	}
	return TRUE;
}

void
axis_music_web_disk_left_out(
	const gchar  *text,
	GArray      **ids,
	GPtrArray   **words
){
	g_auto(GStrv) parts = NULL;
	guint i;
	guint k;

	*ids = g_array_new(FALSE, FALSE, sizeof(gint64));
	*words = g_ptr_array_new();
	if (text == NULL)
		return;
	parts = g_strsplit(text, ".", MAX_NAMED + 1);
	for (i = 0; parts[i] != NULL && i < MAX_NAMED; i++) {
		gchar *dash = strchr(parts[i], '-');
		gint64 id;

		if (dash == NULL)
			continue;
		*dash = '\0';
		id = id_of(parts[i]);
		for (k = 0; id > 0 && k < G_N_ELEMENTS(lefts); k++) {
			if (strcmp(dash + 1, lefts[k].word) != 0)
				continue;
			g_array_append_val(*ids, id);
			g_ptr_array_add(*words, (gpointer)lefts[k].text);
		}
	}
}

/* ── The work ───────────────────────────────────────────────────── */

typedef struct
{
	guint       page;	/* of the list, to go back to */
	gboolean    every;
	GHashTable *ticks;	/* folder id -> the album proposed */
	GArray     *except;	/* every: the page's folders left unticked */
	gboolean    confirm;
	/* Tick all and Untick all: the page as it was, sent back. */
	GHashTable *boxes;	/* folder id: ticked; NULL: as the page starts */
	gboolean    tick_all;	/* ... and which of the two, for the weak */
	gint64      more;	/* folders that wait beyond those of the page */
	gchar      *user;
	GPtrArray  *proposals;	/* AxisMusicDiskProposal, those of the page */
	gint64      total;	/* ... and how many there were in all */
	GArray     *left;	/* folder ids that changed since they were ticked */
	GArray     *why;	/* Left, one for each */
	GArray     *was;	/* the album ticked, one for each */
	GHashTable *names;	/* of @left */
	GArray     *done;	/* confirmed: folder ids */
	GError     *error;
} ConfirmWork;

static void
confirm_work_free(gpointer data)
{
	ConfirmWork *work = data;

	g_clear_pointer(&work->ticks, g_hash_table_unref);
	g_clear_pointer(&work->except, g_array_unref);
	g_clear_pointer(&work->boxes, g_hash_table_unref);
	g_free(work->user);
	g_clear_pointer(&work->proposals, g_ptr_array_unref);
	g_array_unref(work->left);
	g_array_unref(work->why);
	g_array_unref(work->was);
	g_clear_pointer(&work->names, g_hash_table_unref);
	g_array_unref(work->done);
	g_clear_error(&work->error);
	g_free(work);
}

static void
leave_out(
	ConfirmWork *work,
	gint64       unit_id,
	gint64       title_id,
	Left         why
){
	g_array_append_val(work->left, unit_id);
	g_array_append_val(work->why, why);
	g_array_append_val(work->was, title_id);
}

/* Why the ticked folder @unit_id no longer waits with one album proposed.  (A
 * folder that is gone keeps its row until it is forgotten.) */
static gboolean
why_not(
	AxisMusic  *self,
	gint64      unit_id,
	Left       *why,
	GError    **error
){
	g_autoptr(GPtrArray) units = NULL;
	const AxisMusicDiskUnit *unit;
	gint64 total;

	if (!axis_music_disk_list(self, NULL, unit_id, 0, 0, 1, &units, &total, error))
		return FALSE;
	unit = units->len > 0 ? g_ptr_array_index(units, 0) : NULL;
	*why = unit == NULL ? LEFT_GONE : g_strcmp0(unit->state, "asked") != 0 ? LEFT_ANSWERED : unit->candidates->len != 1 ?
		LEFT_CHANGED : LEFT_GONE;
	return TRUE;
}

static void
confirm_run(
	AxisMusic *self,
	gpointer   data
){
	ConfirmWork *work = data;
	g_autoptr(GArray) ids = NULL;
	g_autoptr(GHashTable) seen = g_hash_table_new(g_int64_hash, g_int64_equal);
	GHashTableIter iter;
	gpointer key;
	gpointer value;
	guint i;

	if (!work->every) {
		ids = g_array_new(FALSE, FALSE, sizeof(gint64));
		g_hash_table_iter_init(&iter, work->ticks);
		while (g_hash_table_iter_next(&iter, &key, NULL))
			g_array_append_val(ids, *(gint64 *)key);
	}
	if (!axis_music_disk_proposals(self, ids, work->except, work->boxes != NULL ? MAX_LISTED : AXIS_MUSIC_DISK_CONFIRM_MAX,
	        !work->confirm, &work->proposals, &work->total, &work->error))
		return;
	if (work->boxes == NULL)
		work->more = work->total - (gint64)work->proposals->len;
	/* A folder that Axis proposes another album for than the one ticked. */
	for (i = 0; i < work->proposals->len; ) {
		const AxisMusicDiskProposal *p = g_ptr_array_index(work->proposals, i);
		const gint64 *title = g_hash_table_lookup(work->ticks, &p->unit_id);

		if (title != NULL && *title != p->title_id) {
			leave_out(work, p->unit_id, *title, LEFT_CHANGED);
			g_hash_table_remove(work->ticks, &p->unit_id);
			g_ptr_array_remove_index(work->proposals, i);
			continue;
		}
		g_hash_table_add(seen, (gpointer)&p->unit_id);
		i++;
	}
	/* One that no longer waits with one.  (Of a list longer than one
	 * confirmation, a ticked folder may only be further on.) */
	g_hash_table_iter_init(&iter, work->ticks);
	while (g_hash_table_iter_next(&iter, &key, &value)) {
		Left why;

		if (g_hash_table_contains(seen, key) || (work->every && work->total > work->proposals->len))
			continue;
		if (!why_not(self, *(gint64 *)key, &why, &work->error))
			return;
		leave_out(work, *(gint64 *)key, *(gint64 *)value, why);
	}
	if (!work->confirm) {
		(void)axis_music_disk_names(self, work->left, &work->names, &work->error);
		return;
	}
	for (i = 0; i < work->proposals->len; i++) {
		const AxisMusicDiskProposal *p = g_ptr_array_index(work->proposals, i);
		g_autoptr(GError) local = NULL;

		if (axis_music_disk_answer(self, p->unit_id, p->title_id, work->user, &local)) {
			g_array_append_val(work->done, p->unit_id);
			continue;
		}
		if (local->domain == AXIS_MUSIC_ERROR) {
			leave_out(work, p->unit_id, p->title_id, local->code == AXIS_MUSIC_ERROR_NOT_FOUND ? LEFT_GONE :
				LEFT_REFUSED);
			continue;
		}
		/* The database: the rest would fail alike.  What was confirmed is
		 * said, and what was not. */
		g_warning("music on disk: the answers of %u folders were not saved: %s", work->proposals->len - i,
			local->message);
		for (; i < work->proposals->len; i++) {
			p = g_ptr_array_index(work->proposals, i);
			leave_out(work, p->unit_id, p->title_id, LEFT_FAILED);
		}
	}
}

/* ── The page ───────────────────────────────────────────────────── */

static HtmxNode *
heading(
	guint        level,
	const gchar *text
){
	HtmxNode *node = level == 1 ? HTMX_NODE(htmx_h1_new()) : HTMX_NODE(htmx_h2_new());

	htmx_node_set_text_content(node, text);
	return node;
}

/* Whether the box of @p is ticked: those where every file fits to start with;
 * after Tick all or Untick all the weak as that said, the others as they were. */
static gboolean
is_ticked(
	const ConfirmWork           *work,
	const AxisMusicDiskProposal *p
){
	if (work->boxes == NULL)
		return !p->weak;
	return p->weak ? work->tick_all : g_hash_table_contains(work->boxes, &p->unit_id);
}

/* The button that ticks or unticks the folders that Axis is not sure of, @n of
 * them.  It sends the form as it is and gets the page back; with htmx the part
 * below the page's heading alone. */
static HtmxNode *
tick_button(
	gboolean all,
	guint    n
){
	static const gchar *const path = "/music/on-disk/confirm/ticks";
	HtmxButton *button = htmx_button_new_submit();
	g_autofree gchar *label = all ? g_strdup_printf("Tick all %u", n) : g_strdup("Untick all");
	g_autofree gchar *aria = g_strdup_printf("%s to look at first", label);

	htmx_node_set_text_content(HTMX_NODE(button), label);
	htmx_element_set_id(HTMX_ELEMENT(button), all ? "confirm-tick-all" : "confirm-tick-none");
	htmx_element_set_attribute(HTMX_ELEMENT(button), "aria-label", aria);
	htmx_element_set_attribute(HTMX_ELEMENT(button), "name", "tick");
	htmx_element_set_attribute(HTMX_ELEMENT(button), "value", all ? "all" : "none");
	htmx_element_set_attribute(HTMX_ELEMENT(button), "formaction", path);
	htmx_element_set_attribute(HTMX_ELEMENT(button), "hx-post", path);
	htmx_element_set_attribute(HTMX_ELEMENT(button), "hx-target", "#disk-confirm-page");
	htmx_element_set_attribute(HTMX_ELEMENT(button), "hx-select", "#disk-confirm-page");
	htmx_element_set_attribute(HTMX_ELEMENT(button), "hx-swap", "outerHTML");
	return HTMX_NODE(button);
}

/* One folder: its box, the album, how many of its songs a yes links, and for
 * a weak one why Axis is not sure. */
static HtmxNode *
proposal_row(
	const AxisMusicDiskProposal *p,
	gboolean                     ticked
){
	HtmxTr *row = htmx_tr_new();
	HtmxTd *cell = htmx_td_new();
	HtmxInput *box = htmx_input_new(HTMX_INPUT_CHECKBOX);
	HtmxLabel *label;
	HtmxBdi *name = htmx_bdi_new();
	HtmxBdi *album = htmx_bdi_new();
	g_autofree gchar *id = g_strdup_printf("confirm-%" G_GINT64_FORMAT, p->unit_id);
	g_autofree gchar *field = g_strdup_printf("folder-%" G_GINT64_FORMAT, p->unit_id);
	g_autofree gchar *value = g_strdup_printf("%" G_GINT64_FORMAT, p->title_id);
	g_autofree gchar *songs = p->weighed ? g_strdup_printf("%u of %d", p->songs, p->files) : g_strdup("Not compared");

	htmx_element_set_id(HTMX_ELEMENT(box), id);
	htmx_input_set_name(box, field);
	htmx_input_set_value(box, value);
	htmx_element_set_attribute(HTMX_ELEMENT(box), "autocomplete", "off");
	if (ticked)
		htmx_element_set_attribute(HTMX_ELEMENT(box), "checked", "checked");
	ADD(cell, box);
	label = htmx_label_new_for(id);
	htmx_node_set_text_content(HTMX_NODE(name), p->shown != NULL ? p->shown : "A folder");
	ADD(label, name);
	ADD(cell, label);
	ADD(row, cell);
	cell = htmx_td_new();
	htmx_node_set_text_content(HTMX_NODE(album), p->label != NULL ? p->label : "An album");
	ADD(cell, album);
	ADD(row, cell);
	ADD(row, htmx_td_new_with_text(songs));
	if (p->weak) {
		g_autofree gchar *why = g_strdup_printf("%s%s", p->reason != NULL ? p->reason : "Axis is not sure of this album.",
			!p->weighed ? " Axis has not compared the files with this album yet." : p->songs == 0 ? " None of the files is "
			"a song of this album, so after a yes Axis lists the folder as not recognized." : "");

		ADD(row, htmx_td_new_with_text(why));
	}
	return HTMX_NODE(row);
}

/* The folders that are weak, or not, in a table; %NULL when there are none. */
static HtmxNode *
proposal_part(
	HtmxRequest       *request,
	const ConfirmWork *work,
	gboolean           weak
){
	static const AxisWebColumn columns[] = {
		{ "Folder", AXIS_WEB_COL_NAME },
		{ "Album", AXIS_WEB_COL_WIDE },
		{ "Songs that fit", AXIS_WEB_COL_TEXT },
		{ NULL, 0 }
	};
	static const AxisWebColumn weak_columns[] = {
		{ "Folder", AXIS_WEB_COL_NAME },
		{ "Album", AXIS_WEB_COL_WIDE },
		{ "Songs that fit", AXIS_WEB_COL_TEXT },
		{ "Why Axis is not sure", AXIS_WEB_COL_WIDE },
		{ NULL, 0 }
	};
	HtmxSection *part;
	HtmxTbody *body = htmx_tbody_new();
	HtmxNode *table;
	g_autofree gchar *title = NULL;
	guint n = 0;
	guint i;

	for (i = 0; i < work->proposals->len; i++) {
		const AxisMusicDiskProposal *p = g_ptr_array_index(work->proposals, i);

		if (p->weak != weak)
			continue;
		ADD(body, proposal_row(p, is_ticked(work, p)));
		n++;
	}
	if (n == 0) {
		g_object_unref(body);
		return NULL;
	}
	part = htmx_section_new();
	htmx_element_set_id(HTMX_ELEMENT(part), weak ? "confirm-unsure" : "confirm-fit");
	htmx_element_add_class(HTMX_ELEMENT(part), "title-group");
	title = weak ? g_strdup_printf("%u to look at first", n) : g_strdup_printf("%u where every file fits", n);
	ADD(part, heading(2, title));
	ADD(part, axis_web_storage_text("help", weak ? "These start unticked, since some files do not fit the album, or "
		"their tags name another one. Tick a folder if the album is right all the same." : "These start are ticked. Untick a folder "
		"to leave it in the list."));
	if (weak) {
		AxisWebActionRow *row = axis_web_action_row_new(request);
		HtmxNode *node;

		ADD(part, axis_web_storage_text(NULL, "A folder that you leave unticked stays in the list as a question: its files "
			"stay on disk and nothing is removed, but its songs that are not in Music yet do not show there until you "
			"confirm the album."));
		axis_web_action_row_add(row, AXIS_WEB_ACTION_PLAIN, tick_button(TRUE, n));
		axis_web_action_row_add(row, AXIS_WEB_ACTION_PLAIN, tick_button(FALSE, n));
		node = axis_web_action_row_end(row);
		htmx_element_add_class(HTMX_ELEMENT(node), "disk-bar");
		ADD(part, node);
	}
	table = weak ? axis_web_table_new("disk-unsure", weak_columns) : axis_web_table_new("disk-confirm", columns);
	htmx_element_add_class(HTMX_ELEMENT(table), "pick-table");
	ADD(table, body);
	ADD(part, table);
	return HTMX_NODE(part);
}

/* The folders that are not on the page, though they were ticked. */
static HtmxNode *
left_notice(const ConfirmWork *work)
{
	HtmxDiv *notice;
	HtmxUl *list;
	g_autofree gchar *text = NULL;
	guint i;

	if (work->left->len == 0)
		return NULL;
	notice = htmx_div_new();
	htmx_element_add_class(HTMX_ELEMENT(notice), "notice");
	htmx_element_add_class(HTMX_ELEMENT(notice), "notice-warning");
	text = g_strdup_printf("%u of the folders that you ticked changed since, and %s left out:", work->left->len,
		work->left->len == 1 ? "is" : "are");
	ADD(notice, axis_web_storage_text(NULL, text));
	list = htmx_ul_new();
	for (i = 0; i < work->left->len; i++) {
		const gint64 id = g_array_index(work->left, gint64, i);
		const gchar *name = g_hash_table_lookup(work->names, &id);
		g_autofree gchar *line = name != NULL ? g_strdup_printf("%s: %s.", name, lefts[g_array_index(work->why, Left,
			i)].text) : g_strdup("A folder that Axis no longer has.");

		ADD(list, htmx_li_new_with_text(line));
	}
	ADD(notice, list);
	return HTMX_NODE(notice);
}

/* The row above the folders and below them. */
static HtmxNode *
confirm_row(
	HtmxRequest *request,
	const gchar *back
){
	AxisWebActionRow *row = axis_web_action_row_new(request);
	HtmxNode *node;

	axis_web_action_row_add(row, AXIS_WEB_ACTION_MAIN, axis_web_auth_button("Confirm",
		axis_web_action_class(AXIS_WEB_ACTION_MAIN)));
	axis_web_action_row_link(row, AXIS_WEB_ACTION_PLAIN, back, "Go back to the list");
	node = axis_web_action_row_end(row);
	htmx_element_add_class(HTMX_ELEMENT(node), "disk-bar");
	return node;
}

static HtmxResponse *
confirm_page(
	HtmxRequest *request,
	ConfirmWork *work
){
	g_autoptr(HtmxDiv) content = htmx_div_new();
	HtmxDiv *whole = htmx_div_new();
	g_autoptr(GString) listed = g_string_new(NULL);
	g_autoptr(GHashTable) albums = g_hash_table_new(g_int64_hash, g_int64_equal);
	g_autofree gchar *back = g_strdup_printf("/music/on-disk?show=asked&page=%u", work->page);
	g_autofree gchar *page = g_strdup_printf("%u", work->page);
	g_autofree gchar *text = NULL;
	HtmxNode *form;
	HtmxNode *part;
	guint fit = 0;
	guint weak = 0;
	gboolean all_weak = TRUE;
	guint i;

	ADD(content, heading(1, "Confirm the ticked albums"));
	/* (What Tick all changes: the boxes, and what is said of them.) */
	htmx_element_set_id(HTMX_ELEMENT(whole), "disk-confirm-page");
	ADD(content, whole);
	part = left_notice(work);
	if (part != NULL)
		ADD(whole, part);
	if (work->proposals->len == 0) {
		ADD(whole, axis_web_storage_text("no-results", "No folder is left to confirm."));
		ADD(whole, axis_web_action_link_new(AXIS_WEB_ACTION_PLAIN, back, "Go back to the list"));
		return axis_web_page_respond(request, "Confirm the ticked albums", HTMX_NODE(content));
	}
	for (i = 0; i < work->proposals->len; i++) {
		const AxisMusicDiskProposal *p = g_ptr_array_index(work->proposals, i);

		g_string_append_printf(listed, "%s%" G_GINT64_FORMAT "-%" G_GINT64_FORMAT, i > 0 ? "," : "", p->unit_id,
			p->title_id);
		all_weak = all_weak && p->weak;
		if (!is_ticked(work, p))
			continue;
		if (p->weak) {
			weak++;
			continue;
		}
		fit++;
		g_hash_table_add(albums, (gpointer)&p->title_id);
	}
	/* (Those left out too, so that Tick all names them again.) */
	for (i = 0; i < work->left->len; i++)
		g_string_append_printf(listed, ",%" G_GINT64_FORMAT "-%" G_GINT64_FORMAT, g_array_index(work->left, gint64, i),
			g_array_index(work->was, gint64, i));
	if (weak > 0)
		text = fit == 0 ? g_strdup_printf("%u %s ticked below, and Axis is not sure of %s.", weak, weak == 1 ?
			"folder is" : "folders are", weak == 1 ? "it" : "any of them") :
			g_strdup_printf("%u folders are ticked below, and Axis is not sure of %u of them.", fit + weak, weak);
	else if (fit > 0)
		text = g_strdup_printf("%u %s ticked below, and %s %u %s in Music.", fit, fit == 1 ? "folder is" : "folders are",
			fit == 1 ? "becomes" : "become", g_hash_table_size(albums), g_hash_table_size(albums) == 1 ? "album" :
			"albums");
	else
		text = g_strdup(all_weak ? "No folder is ticked below, since Axis is not sure of any of them." :
			"No folder is ticked below.");
	ADD(whole, axis_web_storage_text(NULL, text));
	ADD(whole, axis_web_storage_text(NULL, "Nothing on disk changes. An album that is new to Music is added with Get this "
		"album off, so Axis downloads nothing for it."));
	ADD(whole, axis_web_storage_text(NULL, "A file that does not fit its album is left alone, and the folder's card names "
		"it. When no file fits, Axis lists the folder as not recognized."));
	if (work->more > 0) {
		g_autofree gchar *more = g_strdup_printf("Axis confirms at most %u folders at once. The other %" G_GINT64_FORMAT
			" stay in the list: tick and confirm them after these.", AXIS_MUSIC_DISK_CONFIRM_MAX, work->more);

		ADD(whole, axis_web_storage_text("notice", more));
	}
	form = axis_web_auth_post_form(request, "/music/on-disk/confirm");
	htmx_element_add_class(HTMX_ELEMENT(form), "pick-form");
	htmx_element_set_id(HTMX_ELEMENT(form), "disk-confirm");
	ADD(form, axis_web_auth_hidden("page", page));
	ADD(form, axis_web_auth_hidden("confirm", "yes"));
	ADD(form, axis_web_auth_hidden("listed", listed->str));
	if (work->more > 0) {
		g_autofree gchar *more = g_strdup_printf("%" G_GINT64_FORMAT, work->more);

		ADD(form, axis_web_auth_hidden("more", more));
	}
	ADD(form, confirm_row(request, back));
	part = proposal_part(request, work, FALSE);
	if (part != NULL)
		ADD(form, part);
	part = proposal_part(request, work, TRUE);
	if (part != NULL)
		ADD(form, part);
	ADD(form, confirm_row(request, back));
	ADD(whole, form);
	return axis_web_page_respond(request, "Confirm the ticked albums", HTMX_NODE(content));
}

static HtmxResponse *
confirm_done(
	AxisMusic   *self,
	HtmxRequest *request,
	gpointer     data
){
	ConfirmWork *work = data;
	g_autoptr(GString) location = NULL;
	guint i;

	(void)self;
	/* (With some confirmed there is no such error: they are said.) */
	if (work->error != NULL)
		return axis_web_internal_error(request, work->error);
	if (!work->confirm)
		return confirm_page(request, work);
	for (i = 0; i < work->proposals->len; i++) {
		const AxisMusicDiskProposal *p = g_ptr_array_index(work->proposals, i);
		guint k;

		for (k = 0; k < work->done->len; k++) {
			if (g_array_index(work->done, gint64, k) == p->unit_id)
				axis_web_storage_audit(request, "music folder %" G_GINT64_FORMAT ": answered %" G_GINT64_FORMAT,
					p->unit_id, p->title_id);
		}
	}
	location = g_string_new(NULL);
	g_string_printf(location, "/music/on-disk?show=asked&page=%u&confirmed=%u", work->page, work->done->len);
	for (i = 0; i < work->left->len && i < MAX_NAMED; i++)
		g_string_append_printf(location, "%s%" G_GINT64_FORMAT "-%s", i == 0 ? "&left=" : ".", g_array_index(work->left,
			gint64, i), lefts[g_array_index(work->why, Left, i)].word);
	if (work->left->len > MAX_NAMED)
		g_string_append_printf(location, "&more=%u", work->left->len - MAX_NAMED);
	return axis_web_place_redirect(request, location->str, NULL, NULL);
}

/* The work of a request, from page @page of the list. */
static ConfirmWork *
confirm_work_new(
	HtmxRequest *request,
	gint64       page
){
	ConfirmWork *work = g_new0(ConfirmWork, 1);

	work->page = (guint)CLAMP(page, 1, (gint64)AXIS_WEB_LIST_PAGE_MAX);
	work->user = g_strdup(axis_web_request_get_username(request));
	work->left = g_array_new(FALSE, FALSE, sizeof(gint64));
	work->why = g_array_new(FALSE, FALSE, sizeof(Left));
	work->was = g_array_new(FALSE, FALSE, sizeof(gint64));
	work->done = g_array_new(FALSE, FALSE, sizeof(gint64));
	return work;
}

static HtmxResponse *
handle_confirm(HtmxRequest *request, GHashTable *params, gpointer user_data)
{
	ConfirmWork *work;
	g_autoptr(GHashTable) ticks = NULL;
	g_autoptr(GArray) here = NULL;
	const gint64 page = id_of(htmx_request_get_form_value(request, "page"));
	const gboolean confirm = g_strcmp0(htmx_request_get_form_value(request, "confirm"), "yes") == 0;
	/* (What is confirmed is what the page listed, folder by folder.) */
	const gboolean every = !confirm && g_strcmp0(htmx_request_get_form_value(request, "every"), "yes") == 0;
	guint i;

	(void)params;
	if (!axis_music_web_disk_ticked(request, &ticks) || !axis_music_web_disk_ids(htmx_request_get_form_value(request,
	        "here"), &here)) {
		g_autofree gchar *text = g_strdup_printf("Axis confirms at most %u folders at once, each with the album that the "
			"list proposed. Nothing was confirmed.", AXIS_MUSIC_DISK_CONFIRM_MAX);

		return axis_web_error_respond(request, 400, "Not confirmed", text);
	}
	if (!every && g_hash_table_size(ticks) == 0) {
		g_autofree gchar *back = g_strdup_printf("/music/on-disk?show=asked&page=%u", (guint)CLAMP(page, 1,
			(gint64)AXIS_WEB_LIST_PAGE_MAX));

		return axis_web_place_redirect(request, back, "none-ticked", NULL);
	}
	work = confirm_work_new(request, page);
	work->every = every;
	work->confirm = confirm;
	if (every) {
		work->except = g_array_new(FALSE, FALSE, sizeof(gint64));
		for (i = 0; i < here->len; i++) {
			if (!g_hash_table_contains(ticks, &g_array_index(here, gint64, i)))
				g_array_append_val(work->except, g_array_index(here, gint64, i));
		}
	}
	work->ticks = g_steal_pointer(&ticks);
	return axis_music_web_dispatch(user_data, request, confirm_run, confirm_done, work, confirm_work_free);
}

/* Tick all or Untick all of the folders that Axis is not sure of: the page
 * again, of the folders that it listed.  Nothing is stored. */
static HtmxResponse *
handle_confirm_ticks(HtmxRequest *request, GHashTable *params, gpointer user_data)
{
	const gchar *tick = htmx_request_get_form_value(request, "tick");
	g_autoptr(GHashTable) boxes = NULL;
	g_autoptr(GHashTable) listed = NULL;
	ConfirmWork *work;

	(void)params;
	if ((g_strcmp0(tick, "all") != 0 && g_strcmp0(tick, "none") != 0) || !axis_music_web_disk_ticked(request, &boxes) ||
	    !listed_read(htmx_request_get_form_value(request, "listed"), &listed))
		return axis_web_error_respond(request, 400, "Not ticked", "Choose what to tick on the page that confirms the "
			"albums. Nothing was confirmed.");
	work = confirm_work_new(request, id_of(htmx_request_get_form_value(request, "page")));
	work->tick_all = strcmp(tick, "all") == 0;
	work->more = id_of(htmx_request_get_form_value(request, "more"));
	work->boxes = g_steal_pointer(&boxes);
	work->ticks = g_steal_pointer(&listed);
	return axis_music_web_dispatch(user_data, request, confirm_run, confirm_done, work, confirm_work_free);
}

void
axis_music_web_disk_confirm_register(
	AxisMusic *self,
	AxisWeb   *web
){
	axis_web_route_full(web, HTMX_METHOD_POST, "/music/on-disk/confirm", AXIS_WEB_ROUTE_ADMIN, handle_confirm, self);
	axis_web_route_full(web, HTMX_METHOD_POST, "/music/on-disk/confirm/ticks", AXIS_WEB_ROUTE_ADMIN, handle_confirm_ticks,
		self);
}
