/*
 * axis-books-import-folder-page.c - the Import folder page of Books
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * (add-books-module, stage 3, design.md section 7.)  /books/import-folder,
 * for administrators: each import folder with its settings (where its books
 * are filed, the format profile of the books it adds, whether it adds
 * books), the files that wait for a person with the reason and what can be
 * done (Choose the book, Try again, Dismiss), the files moved in the last
 * hour, and what was passed by.  Every row has the id item-<id>, which the
 * notice books.import_folder links to; every folder folder-<root id>, which
 * the Storage pages link to.  Nothing on this page deletes a file: Dismiss
 * leaves the file where it is, and the page says so.
 */

#include "modules/books/axis-books-import-folder.h"

#include <string.h>

#include "library/axis-library-name.h"
#include "meta/axis-meta-book.h"
#include "modules/books/axis-books-private.h"
#include "storage/axis-volume-write.h"
#include "web/axis-web-browser-private.h"
#include "web/axis-web-place.h"
#include "web/axis-web-storage-private.h"

#define ADD axis_web_storage_add

/* The longest search taken. */
#define MAX_QUERY_BYTES 200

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
	HtmxNode *node = level == 1 ? HTMX_NODE(htmx_h1_new()) : level == 2 ? HTMX_NODE(htmx_h2_new()) :
		HTMX_NODE(htmx_h3_new());

	htmx_node_set_text_content(node, text);
	return node;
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
	htmx_element_add_class(HTMX_ELEMENT(form), "inline-form");
	if (csrf != NULL)
		ADD(form, csrf);
	return form;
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

/* A form of one button, posting to @action. */
static HtmxNode *
button_form(
	HtmxRequest *request,
	const gchar *action,
	const gchar *label,
	const gchar *css
){
	HtmxForm *form = post_form(request, action);

	ADD(form, submit_button(label, css));
	return HTMX_NODE(form);
}

static gint64
number_of(const gchar *text)
{
	guint64 value = 0;

	if (text == NULL || text[0] == '\0' || strlen(text) > 18 ||
	    !g_ascii_string_to_unsigned(text, 10, 0, G_MAXINT64, &value, NULL))
		return -1;
	return (gint64)value;
}

static gint64
param_of(
	GHashTable  *params,
	const gchar *name
){
	return number_of(params != NULL ? g_hash_table_lookup(params, name) : NULL);
}

static gint64
row_int(
	AxisDbResult *result,
	guint         row,
	guint         column
){
	gint64 value = 0;

	(void)axis_db_result_get_int64(result, row, column, &value);
	return value;
}

static gboolean
row_bool(
	AxisDbResult *result,
	guint         row,
	guint         column
){
	gboolean value = FALSE;

	(void)axis_db_result_get_boolean(result, row, column, &value);
	return value;
}

/* The guide, in a tab of its own. */
static HtmxNode *
guide_line(void)
{
	HtmxP *line = htmx_p_new();
	HtmxA *link = htmx_a_new_with_href(AXIS_WEB_IMPORT_FOLDER_GUIDE_URL);

	htmx_element_add_class(HTMX_ELEMENT(line), "help");
	ADD(line, text_node(HTMX_NODE(htmx_span_new()), NULL, "How to set one up, and what Axis does with each file: "
		"the guide "));
	htmx_node_set_text_content(HTMX_NODE(link), AXIS_WEB_IMPORT_FOLDER_GUIDE_NAME);
	htmx_a_set_target(link, "_blank");
	htmx_a_set_rel(link, "noreferrer noopener");
	ADD(line, link);
	ADD(line, text_node(HTMX_NODE(htmx_span_new()), NULL, "."));
	return HTMX_NODE(line);
}

/* The notice a page shows after an action came back to it. */
static HtmxNode *
done_notice(HtmxRequest *request)
{
	const gchar *done = htmx_request_get_query_param(request, "done");
	const gchar *text = NULL;

	if (g_strcmp0(done, "saved") == 0)
		text = "Saved. Axis looks at the folder again within a minute.";
	else if (g_strcmp0(done, "dismissed") == 0)
		text = "Dismissed. The file stays where it is, and Axis does not look at it again while it stays as it is.";
	else if (g_strcmp0(done, "retried") == 0)
		text = "Axis looks at the file again within a minute.";
	else if (g_strcmp0(done, "chosen") == 0)
		text = "The book is chosen. Axis files the file within a minute, and lists it under Moved in the last hour.";
	return text != NULL ? axis_web_storage_text("notice notice-ok", text) : NULL;
}

/* ── The page's data ────────────────────────────────────────────── */

typedef struct
{
	AxisDbResult *folders;
	AxisDbResult *items;
	AxisDbResult *moved;
	AxisDbResult *dests;
	AxisDbResult *profiles;
	GError       *error;
} PageWork;

static void
page_work_free(gpointer data)
{
	PageWork *work = data;

	g_clear_pointer(&work->folders, axis_db_result_free);
	g_clear_pointer(&work->items, axis_db_result_free);
	g_clear_pointer(&work->moved, axis_db_result_free);
	g_clear_pointer(&work->dests, axis_db_result_free);
	g_clear_pointer(&work->profiles, axis_db_result_free);
	g_clear_error(&work->error);
	g_free(work);
}

static void
page_run(
	AxisBooks *self,
	gpointer   data
){
	PageWork *work = data;

	/* (The settings rows of folders added since the job's last run.) */
	if (!axis_db_pool_exec(self->pool, "INSERT INTO book_import_folder (root_id, dest_root_id, profile_id)"
	        " SELECT r.id, CASE WHEN (SELECT count(*) FROM library_root k WHERE k.media_type = 'books'"
	        "  AND k.mode = 'keep') = 1 THEN (SELECT k.id FROM library_root k WHERE k.media_type = 'books'"
	        "  AND k.mode = 'keep') END, (SELECT p.id FROM book_profile p WHERE p.name = 'Ebook, any format'"
	        "  AND p.built_in) FROM library_root r WHERE r.media_type = 'books' AND r.mode = 'import'"
	        " ON CONFLICT (root_id) DO NOTHING", 0, NULL, NULL, &work->error) ||
	    !axis_db_pool_exec(self->pool, "SELECT r.id, r.name, r.rel_path, v.name, coalesce(f.dest_root_id, 0),"
	        " d.name, dv.name, d.volume_id IS DISTINCT FROM r.volume_id, coalesce(f.profile_id, 0), p.name,"
	        " f.add_books, f.settling, f.others, f.lease_ok IS NOT DISTINCT FROM false, f.look_problem,"
	        " coalesce((extract(epoch FROM f.looked_at) * 1000000)::bigint, 0), d.mode = 'keep'"
	        " FROM library_root r JOIN volume v ON v.id = r.volume_id JOIN book_import_folder f ON f.root_id = r.id"
	        " LEFT JOIN library_root d ON d.id = f.dest_root_id LEFT JOIN volume dv ON dv.id = d.volume_id"
	        " LEFT JOIN book_profile p ON p.id = f.profile_id"
	        " WHERE r.media_type = 'books' AND r.mode = 'import' ORDER BY r.name, r.id", 0, NULL, &work->folders,
	        &work->error) ||
	    !axis_db_pool_exec(self->pool, "SELECT i.id, i.root_id, r.name, i.path, i.kind, i.state, i.reason,"
	        " i.reason_text, i.size_bytes, i.format, i.said_title, i.said_authors, i.said_isbn, coalesce(i.book_id, 0),"
	        " i.candidates::text, (i.sha256 IS NOT NULL),"
	        " CASE WHEN i.claim_name IS NOT NULL THEN v.path || '/" AXIS_VOLUME_WORK_DIR "/' || i.claim_name END"
	        " FROM book_import_item i JOIN library_root r ON r.id = i.root_id JOIN volume v ON v.id = r.volume_id"
	        " WHERE i.state IN ('waiting', 'duplicate', 'refused', 'held')"
	        " OR (i.state = 'identifying' AND i.reason = 'provider')"
	        " OR (i.state = 'done' AND i.claim_name IS NOT NULL AND i.reason IS NOT NULL)"
	        " OR (i.reason = 'failed' AND i.state IN ('settling', 'checking', 'identifying', 'placing'))"
	        " ORDER BY i.kind <> 'book', r.name, i.path, i.id LIMIT 1100", 0, NULL, &work->items, &work->error) ||
	    !axis_db_pool_exec(self->pool, "SELECT i.id, r.name, i.path, coalesce(i.book_id, 0), i.dest_dir, i.dest_name,"
	        " d.name, i.added_book FROM book_import_item i JOIN library_root r ON r.id = i.root_id"
	        " LEFT JOIN library_root d ON d.id = i.dest_root_id"
	        " WHERE i.state = 'done' AND i.finished_at > now() - interval '1 hour' ORDER BY i.finished_at DESC, i.id DESC"
	        " LIMIT 200", 0, NULL, &work->moved, &work->error) ||
	    !axis_db_pool_exec(self->pool, "SELECT r.id, r.name, v.name FROM library_root r JOIN volume v"
	        " ON v.id = r.volume_id WHERE r.media_type = 'books' AND r.mode = 'keep' ORDER BY r.name, r.id", 0, NULL,
	        &work->dests, &work->error) ||
	    !axis_db_pool_exec(self->pool, "SELECT id, name FROM book_profile ORDER BY built_in DESC, name, id", 0, NULL,
	        &work->profiles, &work->error))
		return;
}

/* "Ann Example/saltmere.epub", one line of printable text. */
static gchar *
shown_path(const gchar *stored)
{
	gchar *shown = axis_library_name_display(stored);
	gchar *p;

	for (p = shown; *p != '\0'; p++) {
		if ((guchar)*p < 0x20 || *p == 0x7f)
			*p = '?';
	}
	return shown;
}

/* A select named @name of @result's rows (id, name[, volume]), with @none
 * first when not %NULL; @chosen marked. */
static HtmxNode *
select_field(
	const gchar  *id,
	const gchar  *label_text,
	const gchar  *name,
	AxisDbResult *result,
	gboolean      with_volume,
	const gchar  *none,
	gint64        chosen,
	const gchar  *help
){
	HtmxDiv *field = htmx_div_new();
	HtmxLabel *label = htmx_label_new_for(id);
	HtmxSelect *select = htmx_select_new_with_name(name);
	guint i;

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
	for (i = 0; result != NULL && i < axis_db_result_get_n_rows(result); i++) {
		g_autofree gchar *value = g_strdup_printf("%" G_GINT64_FORMAT, row_int(result, i, 0));
		g_autofree gchar *text = with_volume ? g_strdup_printf("%s, on %s", axis_db_result_get_text(result, i, 1),
			axis_db_result_get_text(result, i, 2)) : g_strdup(axis_db_result_get_text(result, i, 1));
		HtmxOption *option = htmx_option_new_with_value(value, text);

		if (row_int(result, i, 0) == chosen)
			htmx_option_set_selected(option, TRUE);
		ADD(select, option);
	}
	ADD(field, select);
	if (help != NULL)
		ADD(field, axis_web_storage_text("help", help));
	return HTMX_NODE(field);
}

/* One import folder: what it does, in the words of its form, and its
 * settings. */
static HtmxNode *
folder_card(
	HtmxRequest *request,
	PageWork    *work,
	guint        row
){
	AxisDbResult *f = work->folders;
	gint64 root_id = row_int(f, row, 0);
	gint64 dest_id = row_int(f, row, 4);
	gboolean dest_ok = dest_id > 0 && row_bool(f, row, 16);
	g_autofree gchar *card_id = g_strdup_printf("folder-%" G_GINT64_FORMAT, root_id);
	g_autofree gchar *where = g_strdup_printf("%s, on the disk %s.", axis_db_result_get_text(f, row, 2),
		axis_db_result_get_text(f, row, 3));
	g_autofree gchar *does = NULL;
	g_autofree gchar *action = g_strdup_printf(AXIS_BOOKS_IMPORT_FOLDER_PATH "/folders/%" G_GINT64_FORMAT, root_id);
	g_autofree gchar *dest_select = g_strdup_printf("folder-%" G_GINT64_FORMAT "-dest", root_id);
	g_autofree gchar *profile_select = g_strdup_printf("folder-%" G_GINT64_FORMAT "-profile", root_id);
	g_autofree gchar *add_box = g_strdup_printf("folder-%" G_GINT64_FORMAT "-add", root_id);
	HtmxNode *card = axis_web_storage_card(axis_db_result_get_text(f, row, 1));
	HtmxForm *form = post_form(request, action);
	gint64 looked = row_int(f, row, 15);

	htmx_element_set_id(HTMX_ELEMENT(card), card_id);
	ADD(card, axis_web_storage_text("help", where));
	does = g_strdup_printf("Put book files here, or folders of them. Axis takes each file once it stops changing, "
		"checks it, finds its book, and moves it into %s. A file that it cannot match, a second file of a book, and "
		"a locked or broken file stay here, and Axis lists them on this page. Axis never deletes anything here, and "
		"never removes a folder.", dest_ok ? axis_db_result_get_text(f, row, 5) : "the folder chosen below");
	ADD(card, axis_web_storage_text(NULL, does));
	if (!dest_ok)
		ADD(card, axis_web_storage_text("notice notice-warning", "Choose where this folder's books are filed: until "
			"then, Axis checks and identifies the files put here, but moves none of them."));
	else if (row_bool(f, row, 7))
		ADD(card, axis_web_storage_text("help", "The folder's disk is not the destination's, so Axis copies each "
			"file, checks the copy, and then removes the file here."));
	{
		g_autofree gchar *when = axis_web_storage_format_time(looked, "not yet");
		g_autofree gchar *status = g_strdup_printf("Last looked at: %s. Files settling (waiting to stop changing): "
			"%" G_GINT64_FORMAT ". Other files left here, such as covers and .opf files: %" G_GINT64_FORMAT ".",
			when, row_int(f, row, 11), row_int(f, row, 12));

		ADD(card, axis_web_storage_text("help", status));
	}
	if (row_bool(f, row, 13))
		ADD(card, axis_web_storage_text("help", "Axis cannot ask the system here whether a program still writes a "
			"file (a network file system, or files of another owner), so it judges by the file's looks alone: two "
			"looks two minutes apart."));
	if (axis_db_result_get_text(f, row, 14) != NULL)
		ADD(card, axis_web_storage_text("notice notice-warning", axis_db_result_get_text(f, row, 14)));
	ADD(form, select_field(dest_select, "Where its books are filed", "dest", work->dests, TRUE, "None yet", dest_ok ?
		dest_id : 0, "A Books folder that Axis keeps itself."));
	ADD(form, select_field(profile_select, "Format profile of the books it adds", "profile", work->profiles, FALSE,
		NULL, row_int(f, row, 8), "It also says which formats and sizes Axis takes from this folder."));
	ADD(form, axis_web_storage_checkbox_full(add_box, "Add books that Books does not have yet", "add_books", FALSE,
		row_bool(f, row, 10)));
	ADD(form, submit_button("Save", "button-primary"));
	ADD(card, form);
	return card;
}

/* The words for what a file says of itself. */
static gchar *
said_text(
	AxisDbResult *items,
	guint         row
){
	const gchar *title = axis_db_result_get_text(items, row, 10);
	const gchar *authors = axis_db_result_get_text(items, row, 11);
	const gchar *isbn = axis_db_result_get_text(items, row, 12);
	g_autoptr(GString) text = g_string_new("It says: ");

	if (!row_bool(items, row, 15))
		return g_strdup("Axis has not read it.");
	if (title == NULL && authors == NULL && isbn == NULL)
		return g_strdup("It says nothing of its title, its authors or an ISBN.");
	if (title != NULL)
		g_string_append_printf(text, "\"%s\"", title);
	if (authors != NULL)
		g_string_append_printf(text, "%sby %s", title != NULL ? " " : "", authors);
	if (isbn != NULL)
		g_string_append_printf(text, "%sISBN %s", title != NULL || authors != NULL ? ", " : "", isbn);
	g_string_append_c(text, '.');
	return g_string_free(g_steal_pointer(&text), FALSE);
}

/* The candidates of an item that more than one book fits, or the one book
 * that waits to be added: a button each. */
static void
add_candidates(
	HtmxRequest *request,
	HtmxNode    *row_node,
	gint64       item_id,
	const gchar *json
){
	g_autoptr(JsonParser) parser = json_parser_new();
	g_autofree gchar *action = g_strdup_printf(AXIS_BOOKS_IMPORT_FOLDER_PATH "/%" G_GINT64_FORMAT "/choose", item_id);
	JsonArray *list;
	HtmxUl *ul;
	guint i;

	if (json == NULL || !json_parser_load_from_data(parser, json, -1, NULL) ||
	    !JSON_NODE_HOLDS_ARRAY(json_parser_get_root(parser)))
		return;
	list = json_node_get_array(json_parser_get_root(parser));
	ul = htmx_ul_new();
	for (i = 0; i < json_array_get_length(list) && i < 10; i++) {
		JsonObject *o = json_array_get_object_element(list, i);
		HtmxLi *li = htmx_li_new();
		HtmxForm *form;
		g_autofree gchar *value = NULL;
		HtmxInput *hidden = htmx_input_new(HTMX_INPUT_HIDDEN);

		if (o == NULL || !json_object_has_member(o, "t") || !json_object_has_member(o, "l"))
			continue;
		value = g_strdup_printf("%" G_GINT64_FORMAT, json_object_get_int_member(o, "t"));
		form = post_form(request, action);
		ADD(form, text_node(HTMX_NODE(htmx_span_new()), NULL, json_object_get_string_member(o, "l")));
		htmx_input_set_name(hidden, "title");
		htmx_input_set_value(hidden, value);
		ADD(form, hidden);
		ADD(form, submit_button("File it as this book", "button-small"));
		ADD(li, form);
		ADD(ul, li);
	}
	ADD(row_node, ul);
}

/* One file that waits for a person, with what can be done. */
static HtmxNode *
item_row(
	HtmxRequest *request,
	PageWork    *work,
	guint        row
){
	AxisDbResult *items = work->items;
	gint64 id = row_int(items, row, 0);
	const gchar *kind = axis_db_result_get_text(items, row, 4);
	const gchar *state = axis_db_result_get_text(items, row, 5);
	const gchar *reason = axis_db_result_get_text(items, row, 6);
	const gchar *format = axis_db_result_get_text(items, row, 9);
	gboolean book = g_strcmp0(kind, "book") == 0;
	/* A held file is in the work area or, a copy, in the Books folder; a done
	 * one whose claimed file Axis kept is in the work area: no button for any,
	 * for Axis neither moves nor forgets it until a person has. */
	gboolean kept = g_strcmp0(state, "held") == 0 ||
		(axis_db_result_get_text(items, row, 16) != NULL && g_strcmp0(state, "done") == 0);
	g_autofree gchar *row_id = g_strdup_printf("item-%" G_GINT64_FORMAT, id);
	g_autofree gchar *shown = shown_path(axis_db_result_get_text(items, row, 3));
	g_autofree gchar *size = g_format_size_full((guint64)row_int(items, row, 8), G_FORMAT_SIZE_IEC_UNITS);
	g_autofree gchar *facts = NULL;
	g_autofree gchar *said = NULL;
	g_autofree gchar *base = g_strdup_printf(AXIS_BOOKS_IMPORT_FOLDER_PATH "/%" G_GINT64_FORMAT, id);
	g_autofree gchar *retry = g_strdup_printf("%s/retry", base);
	g_autofree gchar *dismiss = g_strdup_printf("%s/dismiss", base);
	g_autofree gchar *choose = g_strdup_printf("%s/choose", base);
	HtmxDiv *node = htmx_div_new();
	HtmxDiv *actions;
	AxisBookFormat fmt = AXIS_BOOK_FORMAT_NONE;

	htmx_element_set_id(HTMX_ELEMENT(node), row_id);
	htmx_element_add_class(HTMX_ELEMENT(node), "card");
	ADD(node, heading(3, shown));
	if (format != NULL)
		(void)axis_book_format_from_name(format, &fmt);
	facts = book ? g_strdup_printf("In the import folder %s. %s, %s.", axis_db_result_get_text(items, row, 2),
		fmt != AXIS_BOOK_FORMAT_NONE ? axis_book_format_label(fmt) : "A book file", size) :
		g_strdup_printf("In the import folder %s.", axis_db_result_get_text(items, row, 2));
	ADD(node, axis_web_storage_text("help", facts));
	if (book) {
		said = said_text(items, row);
		ADD(node, axis_web_storage_text("help", said));
	}
	if (axis_db_result_get_text(items, row, 7) != NULL)
		ADD(node, axis_web_storage_text((g_strcmp0(state, "refused") == 0 && book) || kept ? "notice notice-warning" :
			NULL, axis_db_result_get_text(items, row, 7)));
	/* A file Axis keeps in the work area of its disk: where it is, and no
	 * button, for Axis neither moves nor forgets it until a person has moved
	 * it away. */
	if (kept) {
		const gchar *claimed = axis_db_result_get_text(items, row, 16);
		g_autofree gchar *where = claimed != NULL ?
			g_strdup_printf("Where it is: %s. What you can do: move the file where you want it, or remove it if you "
				"do not want it. Axis lets this row go once the file is no longer there.", claimed) :
			g_strdup("Where it is: in the Books folder, as the text above says. What you can do: rename the file or "
				"move it where you want it, or remove it if you do not want it. Axis lets this row go once the file "
				"is no longer there.");

		ADD(node, axis_web_storage_text("help", where));
		return HTMX_NODE(node);
	}
	if (g_strcmp0(reason, "several") == 0 || g_strcmp0(reason, "not_added") == 0 ||
	    g_strcmp0(reason, "isbn_differs") == 0 || g_strcmp0(reason, "folder_differs") == 0)
		add_candidates(request, HTMX_NODE(node), id, axis_db_result_get_text(items, row, 14));
	/* A file being moved when its handling failed: Axis takes it up again
	 * by itself, and nothing is offered meanwhile. */
	if (g_strcmp0(state, "placing") == 0)
		return HTMX_NODE(node);
	actions = htmx_div_new();
	htmx_element_add_class(HTMX_ELEMENT(actions), "inline-form");
	if (g_strcmp0(state, "duplicate") == 0 && row_int(items, row, 13) > 0) {
		g_autofree gchar *href = g_strdup_printf("/books/%" G_GINT64_FORMAT, row_int(items, row, 13));

		ADD(actions, axis_web_browser_link(href, "Open the book"));
	}
	if (book && row_bool(items, row, 15) && g_strcmp0(state, "refused") != 0 && g_strcmp0(state, "duplicate") != 0)
		ADD(actions, axis_web_browser_link(choose, "Choose the book"));
	if (book && g_strcmp0(reason, "too_many") != 0)
		ADD(actions, button_form(request, retry, "Try again", "button-small"));
	ADD(actions, button_form(request, dismiss, "Dismiss", "button-small"));
	ADD(node, actions);
	ADD(node, axis_web_storage_text("help", "Dismiss leaves the file where it is: Axis deletes nothing, and does not "
		"look at the file again while it stays as it is."));
	return HTMX_NODE(node);
}

static HtmxResponse *
page_done(
	AxisBooks   *self,
	HtmxRequest *request,
	gpointer     data
){
	PageWork *work = data;
	g_autoptr(HtmxDiv) content = htmx_div_new();
	HtmxNode *notice;
	guint n_folders;
	guint n_items;
	guint n_waiting = 0;
	guint n_passed = 0;
	guint i;

	(void)self;
	if (work->error != NULL)
		return axis_web_internal_error(request, work->error);
	n_folders = axis_db_result_get_n_rows(work->folders);
	n_items = axis_db_result_get_n_rows(work->items);
	ADD(content, heading(1, "Import folder"));
	ADD(content, axis_web_page_intro("Put book files into an import folder, and Axis files each into your library: "
		"it waits until a file stops changing, checks it, finds its book, and moves it. The files that need you "
		"are listed here."));
	notice = done_notice(request);
	if (notice != NULL)
		ADD(content, notice);
	ADD(content, guide_line());
	if (n_folders == 0) {
		HtmxP *line = htmx_p_new();

		ADD(line, text_node(HTMX_NODE(htmx_span_new()), NULL, "There is no import folder yet. Open "));
		ADD(line, axis_web_browser_link("/storage", "Storage"));
		ADD(line, text_node(HTMX_NODE(htmx_span_new()), NULL, ", open a disk, and add a library folder for Books "
			"of the kind \"An import folder\". Movies and TV have no import folder yet."));
		ADD(content, line);
	}
	for (i = 0; i < n_folders; i++)
		ADD(content, folder_card(request, work, i));

	for (i = 0; i < n_items; i++) {
		if (g_strcmp0(axis_db_result_get_text(work->items, i, 4), "book") == 0)
			n_waiting++;
		else
			n_passed++;
	}
	{
		HtmxNode *card = axis_web_storage_card("Waiting for you");

		htmx_element_set_id(HTMX_ELEMENT(card), "waiting");
		if (n_waiting == 0)
			ADD(card, axis_web_storage_text("no-results", "No file waits for you."));
		if (n_waiting >= AXIS_BOOKS_IMPORT_MAX_WAITING)
			ADD(card, axis_web_storage_text("notice notice-warning", "1,000 files wait for you: Axis lists new files "
				"without reading them until fewer wait."));
		for (i = 0; i < n_items; i++) {
			if (g_strcmp0(axis_db_result_get_text(work->items, i, 4), "book") == 0)
				ADD(card, item_row(request, work, i));
		}
		ADD(content, card);
	}
	{
		HtmxNode *card = axis_web_storage_card("Moved in the last hour");
		guint n = axis_db_result_get_n_rows(work->moved);

		htmx_element_set_id(HTMX_ELEMENT(card), "moved");
		if (n == 0)
			ADD(card, axis_web_storage_text("no-results", "Axis moved no file in the last hour."));
		for (i = 0; i < n; i++) {
			g_autofree gchar *row_id = g_strdup_printf("item-%" G_GINT64_FORMAT, row_int(work->moved, i, 0));
			g_autofree gchar *shown = shown_path(axis_db_result_get_text(work->moved, i, 2));
			g_autofree gchar *dest = NULL;
			g_autofree gchar *dest_shown = NULL;
			g_autofree gchar *text = NULL;
			HtmxP *line = htmx_p_new();

			if (axis_db_result_get_text(work->moved, i, 4) != NULL && axis_db_result_get_text(work->moved, i, 5) != NULL) {
				g_autoptr(GString) stored = g_string_new(axis_db_result_get_text(work->moved, i, 4));

				g_string_append_c(stored, '/');
				axis_library_name_encode(stored, axis_db_result_get_text(work->moved, i, 5),
					strlen(axis_db_result_get_text(work->moved, i, 5)));
				dest = g_string_free(g_steal_pointer(&stored), FALSE);
				dest_shown = shown_path(dest);
			}
			htmx_element_set_id(HTMX_ELEMENT(line), row_id);
			text = g_strdup_printf("%s, from %s, into %s as %s%s. ", shown, axis_db_result_get_text(work->moved, i, 1),
				axis_db_result_get_text(work->moved, i, 6) != NULL ? axis_db_result_get_text(work->moved, i, 6) :
				"its folder", dest_shown != NULL ? dest_shown : "its name", row_bool(work->moved, i, 7) ?
				" (Axis added its book)" : "");
			ADD(line, text_node(HTMX_NODE(htmx_span_new()), NULL, text));
			if (row_int(work->moved, i, 3) > 0) {
				g_autofree gchar *href = g_strdup_printf("/books/%" G_GINT64_FORMAT, row_int(work->moved, i, 3));

				ADD(line, axis_web_browser_link(href, "Open the book"));
			}
			ADD(card, line);
		}
		ADD(content, card);
	}
	if (n_passed > 0) {
		HtmxNode *card = axis_web_storage_card("Passed by");

		htmx_element_set_id(HTMX_ELEMENT(card), "passed");
		ADD(card, axis_web_storage_text("help", "Archives, links and the like: Axis does not take them, and they make "
			"no notice."));
		for (i = 0; i < n_items; i++) {
			if (g_strcmp0(axis_db_result_get_text(work->items, i, 4), "book") != 0)
				ADD(card, item_row(request, work, i));
		}
		ADD(content, card);
	}
	return axis_web_page_respond(request, "Import folder", HTMX_NODE(content));
}

static HtmxResponse *
handle_page(HtmxRequest *request, GHashTable *params, gpointer user_data)
{
	(void)params;
	return axis_books_web_dispatch(user_data, request, page_run, page_done, g_new0(PageWork, 1), page_work_free);
}

/* ── A person's word ────────────────────────────────────────────── */

typedef enum
{
	WORD_SETTINGS,
	WORD_DISMISS,
	WORD_RETRY,
	WORD_CHOOSE
} Word;

typedef struct
{
	Word                           word;
	gint64                         id;
	gint64                         title_id;
	AxisBooksImportFolderSettings  settings;
	gchar                         *user;
	GError                        *error;
} WordWork;

static void
word_work_free(gpointer data)
{
	WordWork *work = data;

	g_free(work->user);
	g_clear_error(&work->error);
	g_free(work);
}

static void
word_run(
	AxisBooks *self,
	gpointer   data
){
	WordWork *work = data;

	switch (work->word) {
	case WORD_SETTINGS:
		(void)axis_books_import_folder_set(self, work->id, &work->settings, work->user, &work->error);
		break;
	case WORD_DISMISS:
		(void)axis_books_import_item_dismiss(self, work->id, work->user, &work->error);
		break;
	case WORD_RETRY:
		(void)axis_books_import_item_retry(self, work->id, work->user, &work->error);
		break;
	case WORD_CHOOSE:
	default:
		(void)axis_books_import_item_choose(self, work->id, work->title_id, work->user, &work->error);
		break;
	}
}

static HtmxResponse *
word_done(
	AxisBooks   *self,
	HtmxRequest *request,
	gpointer     data
){
	WordWork *work = data;
	static const gchar *const headings[] = { "Not saved", "Not dismissed", "Not tried again", "Not chosen" };
	g_autofree gchar *place = NULL;

	(void)self;
	if (work->error != NULL) {
		g_autofree gchar *message = NULL;

		if (work->error->domain != AXIS_BOOKS_ERROR)
			return axis_web_internal_error(request, work->error);
		message = g_strdup_printf("%c%s%s", g_ascii_toupper(work->error->message[0]), work->error->message + 1,
			g_str_has_suffix(work->error->message, ".") ? "" : ".");
		return axis_web_error_respond_link(request, work->error->code == AXIS_BOOKS_ERROR_NOT_FOUND ? 404 : 400,
			headings[work->word], message, AXIS_BOOKS_IMPORT_FOLDER_PATH, "Open the Import folder page");
	}
	switch (work->word) {
	case WORD_SETTINGS:
		axis_web_storage_audit(request, "import folder %" G_GINT64_FORMAT " settings saved", work->id);
		place = g_strdup_printf("folder-%" G_GINT64_FORMAT, work->id);
		return axis_web_place_redirect(request, AXIS_BOOKS_IMPORT_FOLDER_PATH, "saved", place);
	case WORD_DISMISS:
		axis_web_storage_audit(request, "import folder file %" G_GINT64_FORMAT " dismissed", work->id);
		return axis_web_place_redirect(request, AXIS_BOOKS_IMPORT_FOLDER_PATH, "dismissed", "waiting");
	case WORD_RETRY:
		axis_web_storage_audit(request, "import folder file %" G_GINT64_FORMAT " tried again", work->id);
		return axis_web_place_redirect(request, AXIS_BOOKS_IMPORT_FOLDER_PATH, "retried", "waiting");
	case WORD_CHOOSE:
	default:
		axis_web_storage_audit(request, "import folder file %" G_GINT64_FORMAT " filed as title %" G_GINT64_FORMAT,
			work->id, work->title_id);
		return axis_web_place_redirect(request, AXIS_BOOKS_IMPORT_FOLDER_PATH, "chosen", "moved");
	}
}

static HtmxResponse *
start_word(
	HtmxRequest *request,
	GHashTable  *params,
	gpointer     user_data,
	Word         word
){
	WordWork *work = g_new0(WordWork, 1);

	work->word = word;
	work->user = g_strdup(axis_web_request_get_username(request));
	work->id = param_of(params, "id");
	if (work->id <= 0) {
		word_work_free(work);
		return axis_web_error_respond(request, 404, "Not found", "There is no such file or folder.");
	}
	if (word == WORD_SETTINGS) {
		work->settings.dest_root_id = number_of(htmx_request_get_form_value(request, "dest"));
		work->settings.profile_id = number_of(htmx_request_get_form_value(request, "profile"));
		work->settings.add_books = axis_web_storage_form_yes(request, "add_books");
		if (work->settings.dest_root_id < 0 || work->settings.profile_id < 0) {
			word_work_free(work);
			return axis_web_error_respond(request, 400, "Not saved", "Choose a folder and a format profile.");
		}
	}
	if (word == WORD_CHOOSE) {
		work->title_id = number_of(htmx_request_get_form_value(request, "title"));
		if (work->title_id <= 0) {
			word_work_free(work);
			return axis_web_error_respond(request, 400, "Not chosen", "Choose a book.");
		}
	}
	return axis_books_web_dispatch(user_data, request, word_run, word_done, work, word_work_free);
}

static HtmxResponse *
handle_settings(HtmxRequest *request, GHashTable *params, gpointer user_data)
{
	return start_word(request, params, user_data, WORD_SETTINGS);
}

static HtmxResponse *
handle_dismiss(HtmxRequest *request, GHashTable *params, gpointer user_data)
{
	return start_word(request, params, user_data, WORD_DISMISS);
}

static HtmxResponse *
handle_retry(HtmxRequest *request, GHashTable *params, gpointer user_data)
{
	return start_word(request, params, user_data, WORD_RETRY);
}

static HtmxResponse *
handle_choose(HtmxRequest *request, GHashTable *params, gpointer user_data)
{
	return start_word(request, params, user_data, WORD_CHOOSE);
}

/* ── Choose the book: a search as Add a book's ──────────────────── */

typedef struct
{
	gint64                      id;
	gchar                      *query;
	gchar                      *isbn;
	gboolean                    too_long;
	AxisDbResult               *item;
	const AxisMetaProviderInfo *provider;
	AxisMetaSearchAnswer        answer;
	gchar                      *problem;
	GError                     *error;
} ChooseWork;

static void
choose_work_free(gpointer data)
{
	ChooseWork *work = data;

	g_free(work->query);
	g_free(work->isbn);
	g_clear_pointer(&work->item, axis_db_result_free);
	axis_meta_search_answer_clear(&work->answer);
	g_free(work->problem);
	g_clear_error(&work->error);
	g_free(work);
}

static void
choose_run(
	AxisBooks *self,
	gpointer   data
){
	ChooseWork *work = data;
	g_autofree gchar *id = g_strdup_printf("%" G_GINT64_FORMAT, work->id);
	g_autoptr(GError) local = NULL;
	const gchar *params[1];
	gboolean ok;

	params[0] = id;
	if (!axis_db_pool_exec(self->pool, "SELECT i.path, r.name, i.said_title, i.said_authors, i.said_isbn"
	        " FROM book_import_item i JOIN library_root r ON r.id = i.root_id WHERE i.id = $1::bigint"
	        " AND i.kind = 'book' AND i.sha256 IS NOT NULL AND i.state IN ('waiting', 'identifying')", 1, params,
	        &work->item, &work->error))
		return;
	if (axis_db_result_get_n_rows(work->item) == 0)
		return;
	/* With no search yet: what the file says. */
	if (work->query == NULL && !work->too_long) {
		const gchar *title = axis_db_result_get_text(work->item, 0, 2);
		const gchar *authors = axis_db_result_get_text(work->item, 0, 3);

		if (axis_db_result_get_text(work->item, 0, 4) != NULL)
			work->query = g_strdup(axis_db_result_get_text(work->item, 0, 4));
		else if (title != NULL)
			work->query = g_strdup_printf("%s%s%s", title, authors != NULL ? " " : "", authors != NULL ? authors : "");
		if (work->query != NULL)
			work->isbn = axis_meta_isbn13_of(work->query);
	}
	work->provider = axis_books_provider(self);
	if (work->query == NULL || work->provider == NULL)
		return;
	if (work->isbn != NULL)
		ok = axis_meta_find(self->meta, work->provider->name, AXIS_META_KIND_BOOK, AXIS_META_ISBN_SCHEME, work->isbn,
			AXIS_BOOKS_META_WAIT_MS, &work->answer, &local);
	else
		ok = axis_meta_search(self->meta, work->provider->name, AXIS_META_KIND_BOOK, work->query, 0,
			AXIS_BOOKS_META_WAIT_MS, &work->answer, &local);
	if (!ok) {
		if (!g_error_matches(local, AXIS_META_ERROR, AXIS_META_ERROR_INVALID)) {
			work->error = g_steal_pointer(&local);
			return;
		}
		work->problem = g_strdup(local->message);
		memset(&work->answer, 0, sizeof(work->answer));
	}
}

static HtmxResponse *
choose_done(
	AxisBooks   *self,
	HtmxRequest *request,
	gpointer     data
){
	ChooseWork *work = data;
	g_autoptr(HtmxDiv) content = htmx_div_new();
	g_autofree gchar *action = g_strdup_printf(AXIS_BOOKS_IMPORT_FOLDER_PATH "/%" G_GINT64_FORMAT "/choose", work->id);
	g_autofree gchar *shown = NULL;
	g_autofree gchar *intro = NULL;
	HtmxForm *search = htmx_form_new();
	HtmxInput *box = htmx_input_new(HTMX_INPUT_SEARCH);
	HtmxLabel *label = htmx_label_new_for("import-q");
	guint n = work->answer.titles != NULL ? work->answer.titles->len : 0;
	guint i;

	(void)self;
	if (work->error != NULL)
		return axis_web_internal_error(request, work->error);
	if (work->item == NULL || axis_db_result_get_n_rows(work->item) == 0)
		return axis_web_error_respond_link(request, 404, "Not found", "That file does not wait for its book.",
			AXIS_BOOKS_IMPORT_FOLDER_PATH, "Open the Import folder page");
	shown = shown_path(axis_db_result_get_text(work->item, 0, 0));
	ADD(content, heading(1, "Choose the book"));
	intro = g_strdup_printf("Find the book that %s, in the import folder %s, is, and file it as that book. A book "
		"Books does not have yet is added, monitored, into the folder's destination.", shown,
		axis_db_result_get_text(work->item, 0, 1));
	ADD(content, axis_web_page_intro(intro));
	htmx_element_set_attribute(HTMX_ELEMENT(search), "method", "get");
	htmx_element_set_attribute(HTMX_ELEMENT(search), "action", action);
	htmx_element_set_attribute(HTMX_ELEMENT(search), "role", "search");
	htmx_element_add_class(HTMX_ELEMENT(search), "inline-form");
	{
		HtmxDiv *field = htmx_div_new();

		htmx_element_add_class(HTMX_ELEMENT(field), "field");
		htmx_node_set_text_content(HTMX_NODE(label), "Title, author or ISBN");
		ADD(field, label);
		htmx_element_set_id(HTMX_ELEMENT(box), "import-q");
		htmx_input_set_name(box, "q");
		htmx_element_set_attribute(HTMX_ELEMENT(box), "maxlength", "200");
		if (work->query != NULL)
			htmx_input_set_value(box, work->query);
		ADD(field, box);
		ADD(search, field);
	}
	ADD(search, submit_button("Find", "button-primary"));
	ADD(content, search);
	if (work->too_long)
		ADD(content, axis_web_storage_text("notice notice-warning", "That search is too long."));
	else if (work->query != NULL && work->provider == NULL)
		ADD(content, axis_web_storage_text("notice notice-warning", "No books provider can answer now, so nothing "
			"can be found. The Book details page says why."));
	if (work->problem != NULL)
		ADD(content, axis_web_storage_text("notice notice-warning", work->problem));
	if (work->answer.saved && work->provider != NULL)
		ADD(content, axis_web_storage_text("notice notice-warning", "The books provider did not answer now: this is "
			"what it answered before, if anything."));
	if (work->query != NULL && work->provider != NULL && n == 0 && work->problem == NULL)
		ADD(content, axis_web_storage_text("no-results", "Nothing matches. Check the spelling, or try the author's "
			"name or an ISBN."));
	if (n > 0) {
		HtmxUl *ul = htmx_ul_new();

		for (i = 0; i < n; i++) {
			const AxisMetaTitle *title = g_ptr_array_index(work->answer.titles, i);
			g_autoptr(GString) text = NULL;
			g_autofree gchar *value = NULL;
			HtmxLi *li;
			HtmxForm *form;
			HtmxInput *hidden;
			guint k;

			if (title->id <= 0 || title->kind != AXIS_META_KIND_BOOK || title->title == NULL)
				continue;
			text = g_string_new(title->title);
			if (title->year > 0)
				g_string_append_printf(text, " (%d)", title->year);
			if (title->book != NULL && title->book->credits != NULL && title->book->credits->len > 0) {
				g_string_append(text, " by ");
				for (k = 0; k < title->book->credits->len && k < 3; k++)
					g_string_append_printf(text, "%s%s", k > 0 ? ", " : "",
						((const AxisMetaBookCredit *)g_ptr_array_index(title->book->credits, k))->name);
			}
			value = g_strdup_printf("%" G_GINT64_FORMAT, title->id);
			li = htmx_li_new();
			form = post_form(request, action);
			hidden = htmx_input_new(HTMX_INPUT_HIDDEN);
			ADD(form, text_node(HTMX_NODE(htmx_span_new()), NULL, text->str));
			htmx_input_set_name(hidden, "title");
			htmx_input_set_value(hidden, value);
			ADD(form, hidden);
			ADD(form, submit_button("File it as this book", "button-small"));
			ADD(li, form);
			ADD(ul, li);
		}
		ADD(content, ul);
	}
	{
		HtmxP *back = htmx_p_new();

		ADD(back, axis_web_browser_link(AXIS_BOOKS_IMPORT_FOLDER_PATH, "Back to the Import folder page"));
		ADD(content, back);
	}
	return axis_web_page_respond(request, "Choose the book", HTMX_NODE(content));
}

static HtmxResponse *
handle_choose_page(HtmxRequest *request, GHashTable *params, gpointer user_data)
{
	ChooseWork *work = g_new0(ChooseWork, 1);
	const gchar *raw = htmx_request_get_query_param(request, "q");

	work->id = param_of(params, "id");
	if (work->id <= 0) {
		choose_work_free(work);
		return axis_web_error_respond(request, 404, "Not found", "There is no such file.");
	}
	if (raw != NULL && (strlen(raw) > MAX_QUERY_BYTES || !g_utf8_validate(raw, -1, NULL))) {
		work->too_long = TRUE;
	} else if (raw != NULL) {
		work->query = axis_meta_query_clean(raw);
		if (work->query != NULL && g_utf8_strlen(work->query, -1) < 2)
			g_clear_pointer(&work->query, g_free);
		if (work->query != NULL)
			work->isbn = axis_meta_isbn13_of(work->query);
	}
	return axis_books_web_dispatch(user_data, request, choose_run, choose_done, work, choose_work_free);
}

void
axis_books_import_folder_register(
	AxisBooks *self,
	AxisWeb   *web
){
	axis_web_route_full(web, HTMX_METHOD_GET, AXIS_BOOKS_IMPORT_FOLDER_PATH, AXIS_WEB_ROUTE_ADMIN, handle_page, self);
	axis_web_route_full(web, HTMX_METHOD_POST, AXIS_BOOKS_IMPORT_FOLDER_PATH "/folders/:id", AXIS_WEB_ROUTE_ADMIN,
		handle_settings, self);
	axis_web_route_full(web, HTMX_METHOD_POST, AXIS_BOOKS_IMPORT_FOLDER_PATH "/:id/dismiss", AXIS_WEB_ROUTE_ADMIN,
		handle_dismiss, self);
	axis_web_route_full(web, HTMX_METHOD_POST, AXIS_BOOKS_IMPORT_FOLDER_PATH "/:id/retry", AXIS_WEB_ROUTE_ADMIN,
		handle_retry, self);
	axis_web_route_full(web, HTMX_METHOD_GET, AXIS_BOOKS_IMPORT_FOLDER_PATH "/:id/choose", AXIS_WEB_ROUTE_ADMIN,
		handle_choose_page, self);
	axis_web_route_full(web, HTMX_METHOD_POST, AXIS_BOOKS_IMPORT_FOLDER_PATH "/:id/choose", AXIS_WEB_ROUTE_ADMIN,
		handle_choose, self);
}
