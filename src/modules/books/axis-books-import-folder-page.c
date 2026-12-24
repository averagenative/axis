/*
 * axis-books-import-folder-page.c - the Import folder page of Books
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * (add-books-module, stage 3, design.md section 7.)  /books/import-folder,
 * for administrators: each import folder with its settings (where its books
 * are filed, the format profile of the books it adds, whether it adds
 * books, whether it cleans up after filing), the files that wait for a
 * person with the reason and what can be done (Choose the book, Try the
 * import again where that can end another way, Force import for a second
 * copy of a book that has a file, Delete this file, Dismiss), a Delete for
 * each kind of reason that more
 * than one file waits for, the files moved in the last hour, the files moved
 * to the recycle folder that it still keeps, and what was passed by.  The
 * card of a file that waits is made for a person who has never seen the file:
 * what it says it is, or its name; its format, size and length; why it waits;
 * what is in it; each book offered with why, and what tells it from the
 * next, from what Axis has stored (no provider is asked for the page); and
 * the file's path.  Every row
 * has the id item-<id>, which the notice books.import_folder links to; every
 * folder folder-<root id>, which the Storage pages link to.  A delete is
 * asked on a page of its own that says which files go, that they go to the
 * recycle folder of their disk and for how long, and that nothing in the
 * library changes, and posts the five values of each file it showed: a file
 * that is not that one any more stays.  Force import is asked the same way,
 * on a page that names the file and each file of its book that it replaces.
 * Dismiss leaves the file where it is.
 */

#include "modules/books/axis-books-import-folder.h"

#include <string.h>

#include "import/axis-import.h"
#include "library/axis-library-name.h"
#include "meta/axis-meta-book.h"
#include "modules/books/axis-books-private.h"
#include "storage/axis-volume-write.h"
#include "web/axis-web-browser-private.h"
#include "web/axis-web-place.h"
#include "web/axis-web-storage-private.h"
#include "web/axis-web-text.h"
#include "web/axis-web-action-row.h"

#define ADD axis_web_storage_add

/* The longest search taken. */
#define MAX_QUERY_BYTES 200
/* The most characters of a title and of the authors in a card's heading. */
#define HEADING_TITLE   200
#define HEADING_AUTHORS 100
/* From this many pages on, a file is long for one novel. */
#define LONG_PAGES 1500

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

/* The notice a page shows after an action came back to it.  (The row of a
 * file filed is kept for as long as a recycled file, so "Moved in the last
 * hour" lists it only when that is an hour or more.) */
static HtmxNode *
done_notice(
	HtmxRequest *request,
	gint64       retention_s
){
	const gchar *done = htmx_request_get_query_param(request, "done");
	const gchar *text = NULL;
	gboolean listed = retention_s >= 3600;

	if (g_strcmp0(done, "saved") == 0)
		text = "Saved. Axis looks at the folder again within a minute.";
	else if (g_strcmp0(done, "dismissed") == 0)
		text = "Dismissed. The file stays where it is, and Axis does not look at it again while it stays as it is.";
	else if (g_strcmp0(done, "retried") == 0)
		text = "Axis tries the import again within a minute.";
	else if (g_strcmp0(done, "forced") == 0)
		text = listed ? "Axis files the file in place of its book's within a minute, and lists it under Moved in the last "
			"hour. If it cannot, the file waits here again, and says why." : "Axis files the file in place of its book's "
			"within a minute, and the book's history says so. If it cannot, the file waits here again, and says why.";
	else if (g_strcmp0(done, "chosen") == 0)
		text = listed ? "The book is chosen. Axis files the file within a minute, and lists it under Moved in the last "
			"hour." : "The book is chosen. Axis files the file within a minute, and the book's history says so.";
	else if (g_strcmp0(done, "deleted") == 0)
		text = "Deleted: Axis moved the file to the recycle folder of its disk, and lists it under Moved to the "
			"recycle folder.";
	else if (g_strcmp0(done, "deleted-some") == 0)
		text = "Axis moved some of the files to the recycle folder of their disk. The others are not the files the "
			"page showed any more (they changed, or another file has the name now), are no longer there, no longer "
			"wait for you, or their disk refused: those that are still there stay, and Axis looks at them again.";
	else if (g_strcmp0(done, "not-deleted") == 0)
		return axis_web_storage_text("notice notice-warning", "Not deleted: the files are not the ones the page "
			"showed any more (they changed, or another file has the name now), are no longer there, or their disk "
			"refused. A file that is still there stays, and Axis looks at it again.");
	return text != NULL ? axis_web_storage_text("notice notice-ok", text) : NULL;
}

/* What files waiting for one reason are called: "locked files". */
typedef struct
{
	const gchar *reason;
	const gchar *one;
	const gchar *many;
} ReasonWords;

static const ReasonWords reason_words[] = {
	{ "locked", "locked file", "locked files" },
	{ "broken", "broken file", "broken files" },
	{ "not_format", "file that is not what its name says", "files that are not what their names say" },
	{ "too_small", "file too small to be a book", "files too small to be a book" },
	{ "too_large", "file larger than the profile takes", "files larger than the profile takes" },
	{ "format_not_taken", "file of a format the profile does not take", "files of a format the profile does not take" },
	{ "has_file", "second copy of a book that has a file", "second copies of books that have a file" },
	{ "better_format", "better format than its book's file", "better formats than their books' files" },
	{ AXIS_BOOKS_IMPORT_FORCE_FAILED, "file whose import Axis could not force",
	  "files whose import Axis could not force" },
	{ "no_book", "file that fits no book", "files that fit no book" },
	{ "several", "file that more than one book fits", "files that more than one book fits" },
	{ "isbn_differs", "file whose ISBN is another book's", "files whose ISBN is another book's" },
	{ "folder_differs", "file whose folders name another book", "files whose folders name another book" },
	{ "folder_alike", "file that Axis cannot tell from another of its folder",
	  "files that Axis cannot tell from others of their folder" },
	{ "not_added", "file of a book that Books does not have", "files of books that Books does not have" },
	{ "no_destination", "file with no folder to be filed into", "files with no folder to be filed into" },
	{ "too_many", "file not read yet", "files not read yet" },
	{ "cannot_move", "file that Axis cannot move", "files that Axis cannot move" },
	{ "changed", "file that changed while Axis moved it", "files that changed while Axis moved them" },
	{ "copy_differs", "file whose copy was not the same", "files whose copies were not the same" },
	{ "copy_failed", "file Axis could not copy", "files Axis could not copy" },
	{ "dest_unwritable", "file with no folder in the library", "files with no folder in the library" },
	{ "name_taken", "file whose name is taken in the library", "files whose names are taken in the library" },
	{ "lost", "file Axis lost track of", "files Axis lost track of" },
	{ "failed", "file Axis could not handle", "files Axis could not handle" },
};

/* "3 locked files", "1 second copy of a book that has a file". */
static gchar *
reason_count(
	const gchar *reason,
	guint        n
){
	guint i;

	for (i = 0; i < G_N_ELEMENTS(reason_words); i++) {
		if (g_strcmp0(reason, reason_words[i].reason) == 0)
			return axis_web_count(n, reason_words[i].one, reason_words[i].many);
	}
	return axis_web_count(n, "file that waits for you", "files that wait for you");
}

/* A reason as a page takes it: a code of letters and underscores. */
static gboolean
reason_valid(const gchar *reason)
{
	const gchar *p;

	if (reason == NULL || reason[0] == '\0' || strlen(reason) > 40)
		return FALSE;
	for (p = reason; *p != '\0'; p++) {
		if (!(g_ascii_islower(*p) || *p == '_'))
			return FALSE;
	}
	return TRUE;
}

/* Where the recycle folder is, and how long it keeps a file: the words of
 * a page that deletes. */
static gchar *
recycle_words(
	const gchar *volume_path,
	gint64       retention_s,
	gboolean     many
){
	g_autofree gchar *when = axis_import_retention_words(retention_s);

	if (retention_s <= 0)
		return g_strdup_printf("Axis moves %s into the recycle folder of the disk (%s/" AXIS_VOLUME_RECYCLE_DIR "), "
			"which keeps nothing now (import.recycle_retention is 0): %s deleted for good at the next clean-up, "
			"within the hour, and cannot be brought back.", many ? "them" : "it", volume_path != NULL ? volume_path :
			"the disk's top", many ? "they are" : "it is");
	return g_strdup_printf("Axis moves %s into the recycle folder of the disk (%s/" AXIS_VOLUME_RECYCLE_DIR "), under "
		"%s path in the import folder, and deletes %s from there %s. Until then you can take %s back from there "
		"yourself: put %s somewhere other than the import folder, since with Clean up after filing on, Axis removes "
		"a second copy put back there again.", many ? "them" : "it", volume_path != NULL ? volume_path :
		"the disk's top", many ? "their" : "its", many ? "them" : "it", when, many ? "them" : "it", many ? "them" :
		"it");
}

/* ── The page's data ────────────────────────────────────────────── */

typedef struct
{
	AxisDbResult *folders;
	AxisDbResult *items;
	AxisDbResult *offers;	/* what is known of the books that the files of @items are offered */
	GHashTable   *offer_rows;	/* "<item> <title>" -> the row of @offers, + 1 */
	AxisDbResult *moved;
	AxisDbResult *replaced;	/* the files that those of @moved replaced */
	AxisDbResult *removed;
	AxisDbResult *dests;
	AxisDbResult *profiles;
	gint64        retention_s;
	GError       *error;
} PageWork;

static void
page_work_free(gpointer data)
{
	PageWork *work = data;

	g_clear_pointer(&work->folders, axis_db_result_free);
	g_clear_pointer(&work->items, axis_db_result_free);
	g_clear_pointer(&work->offers, axis_db_result_free);
	g_clear_pointer(&work->offer_rows, g_hash_table_unref);
	g_clear_pointer(&work->moved, axis_db_result_free);
	g_clear_pointer(&work->replaced, axis_db_result_free);
	g_clear_pointer(&work->removed, axis_db_result_free);
	g_clear_pointer(&work->dests, axis_db_result_free);
	g_clear_pointer(&work->profiles, axis_db_result_free);
	g_clear_error(&work->error);
	g_free(work);
}

/* What Axis has stored of the books that the files are offered: the year, the
 * series and the place in it, whether the file's ISBN is one of its editions'
 * (as stored, or as the provider @1 answered when it was asked for it), and
 * the formats of the files of the book that Books has of it. */
#define OFFERS \
	"WITH w AS (SELECT i.id, i.said_isbn, (c.v ->> 't')::bigint AS t FROM book_import_item i" \
	"  CROSS JOIN LATERAL jsonb_array_elements(i.candidates) c(v) WHERE i.state = 'waiting' AND i.candidates IS NOT NULL" \
	"  ORDER BY i.id LIMIT 11000)" \
	" SELECT w.id, w.t, m.title, coalesce(m.year, 0), s.name, s.position," \
	" EXISTS (SELECT 1 FROM meta_book_edition e WHERE e.isbn13 = w.said_isbn AND e.title_id = w.t)" \
	"  OR EXISTS (SELECT 1 FROM meta_search q WHERE q.provider = $1 AND q.kind = 'book' AND q.lookup = 'find'" \
	"   AND q.query = '" AXIS_META_ISBN_SCHEME ":' || w.said_isbn AND q.year = 0 AND w.t = ANY (q.result_ids))," \
	" b.id IS NOT NULL, (SELECT string_agg(DISTINCT bf.format, ',' ORDER BY bf.format) FROM book_file bf" \
	"  JOIN library_file lf ON lf.id = bf.file_id WHERE bf.book_id = b.id AND lf.state = 'present')" \
	" FROM w JOIN meta_title m ON m.id = w.t LEFT JOIN book b ON b.title_id = w.t" \
	" LEFT JOIN LATERAL (SELECT ms.name, mm.position FROM meta_book_series_member mm JOIN meta_book_series ms" \
	"  ON ms.id = mm.series_id WHERE mm.title_id = w.t ORDER BY mm.main DESC, ms.name, ms.id LIMIT 1) s ON true"

static gchar *
offer_key(
	gint64 item_id,
	gint64 title_id
){
	return g_strdup_printf("%" G_GINT64_FORMAT " %" G_GINT64_FORMAT, item_id, title_id);
}

static void
page_run(
	AxisBooks *self,
	gpointer   data
){
	PageWork *work = data;
	const AxisMetaProviderInfo *provider = axis_books_provider(self);
	const gchar *params[1];
	guint i;

	params[0] = provider != NULL ? provider->name : "";
	work->retention_s = axis_books_import_folder_retention(self);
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
	        " coalesce((extract(epoch FROM f.looked_at) * 1000000)::bigint, 0), d.mode = 'keep', f.cleanup, v.path"
	        " FROM library_root r JOIN volume v ON v.id = r.volume_id JOIN book_import_folder f ON f.root_id = r.id"
	        " LEFT JOIN library_root d ON d.id = f.dest_root_id LEFT JOIN volume dv ON dv.id = d.volume_id"
	        " LEFT JOIN book_profile p ON p.id = f.profile_id"
	        " WHERE r.media_type = 'books' AND r.mode = 'import' ORDER BY r.name, r.id", 0, NULL, &work->folders,
	        &work->error) ||
	    !axis_db_pool_exec(self->pool, "SELECT i.id, i.root_id, r.name, i.path, i.kind, i.state, i.reason,"
	        " i.reason_text, i.size_bytes, i.format, i.said_title, i.said_authors, i.said_isbn, coalesce(i.book_id, 0),"
	        " i.candidates::text, (i.sha256 IS NOT NULL),"
	        " CASE WHEN i.claim_name IS NOT NULL THEN v.path || '/" AXIS_VOLUME_WORK_DIR "/' || i.claim_name END,"
	        /* A Force import has something to replace: the book has a file, and
	         * none of it waits in an ingest folder. */
	        " EXISTS (SELECT 1 FROM book_file bf JOIN library_file lf ON lf.id = bf.file_id"
	        "  WHERE bf.book_id = i.book_id AND lf.state = 'present') AND NOT EXISTS (SELECT 1 FROM book_handover h"
	        "  WHERE h.book_id = i.book_id AND h.state IN ('handed', 'not_taken')),"
	        " coalesce(i.pages, 0), i.contents::text"
	        " FROM book_import_item i JOIN library_root r ON r.id = i.root_id JOIN volume v ON v.id = r.volume_id"
	        " WHERE i.state IN ('waiting', 'duplicate', 'refused', 'held')"
	        " OR (i.state = 'identifying' AND i.reason = 'provider')"
	        " OR (i.state = 'done' AND i.claim_name IS NOT NULL AND i.reason IS NOT NULL)"
	        " OR (i.reason = 'failed' AND i.state IN ('settling', 'checking', 'identifying', 'placing'))"
	        " OR (i.reason = '" AXIS_BOOKS_IMPORT_FORCE_WAITS "' AND i.state = 'placing')"
	        " ORDER BY i.kind <> 'book', r.name, i.path, i.id LIMIT 1100", 0, NULL, &work->items, &work->error) ||
	    !axis_db_pool_exec(self->pool, OFFERS, 1, params, &work->offers, &work->error) ||
	    !axis_db_pool_exec(self->pool, "SELECT i.id, r.name, i.path, coalesce(i.book_id, 0), i.dest_dir, i.dest_name,"
	        " d.name, i.added_book FROM book_import_item i JOIN library_root r ON r.id = i.root_id"
	        " LEFT JOIN library_root d ON d.id = i.dest_root_id"
	        " WHERE i.state = 'done' AND (i.finished_at > now() - interval '1 hour' OR EXISTS (SELECT 1"
	        "  FROM book_import_replace p WHERE p.item_id = i.id AND p.state = 'asked'))"
	        " ORDER BY i.finished_at DESC, i.id DESC LIMIT 200", 0, NULL, &work->moved, &work->error) ||
	    !axis_db_pool_exec(self->pool, "SELECT p.item_id, p.rel_path, p.format, p.state, p.note"
	        " FROM book_import_replace p JOIN book_import_item i ON i.id = p.item_id"
	        " WHERE i.state = 'done' AND (i.finished_at > now() - interval '1 hour' OR p.state = 'asked')"
	        " ORDER BY p.item_id, p.id LIMIT 1000", 0, NULL, &work->replaced, &work->error) ||
	    !axis_db_pool_exec(self->pool, "SELECT m.id, r.name, m.path, m.kind, m.by_user, c.recycle_path, c.state,"
	        " coalesce((extract(epoch FROM c.remove_after) * 1000000)::bigint, 0), v.path"
	        " FROM book_import_removal m JOIN import_recycle c ON c.id = m.recycle_id"
	        " JOIN library_root r ON r.id = m.root_id JOIN volume v ON v.id = c.volume_id"
	        " WHERE c.state IN ('moving', 'kept') ORDER BY m.id DESC LIMIT 200", 0, NULL, &work->removed,
	        &work->error) ||
	    !axis_db_pool_exec(self->pool, "SELECT r.id, r.name, v.name FROM library_root r JOIN volume v"
	        " ON v.id = r.volume_id WHERE r.media_type = 'books' AND r.mode = 'keep' ORDER BY r.name, r.id", 0, NULL,
	        &work->dests, &work->error) ||
	    !axis_db_pool_exec(self->pool, "SELECT id, name FROM book_profile ORDER BY built_in DESC, name, id", 0, NULL,
	        &work->profiles, &work->error))
		return;
	work->offer_rows = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
	for (i = 0; i < axis_db_result_get_n_rows(work->offers); i++)
		g_hash_table_replace(work->offer_rows, offer_key(row_int(work->offers, i, 0), row_int(work->offers, i, 1)),
			GUINT_TO_POINTER(i + 1));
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
	g_autofree gchar *cleanup_box = g_strdup_printf("folder-%" G_GINT64_FORMAT "-cleanup", root_id);
	g_autofree gchar *when = axis_import_retention_words(work->retention_s);
	g_autofree gchar *cleanup_help = NULL;
	HtmxNode *card = axis_web_storage_card(axis_db_result_get_text(f, row, 1));
	HtmxForm *form = post_form(request, action);
	gint64 looked = row_int(f, row, 15);
	gboolean cleanup = row_bool(f, row, 17);

	htmx_element_set_id(HTMX_ELEMENT(card), card_id);
	ADD(card, axis_web_storage_text("help", where));
	does = cleanup ? g_strdup_printf("Put book files here, or folders of them. Axis takes each file once it stops "
		"changing, checks it, finds its book, and moves it into %s. Once a book is filed, Axis cleans up after it: "
		"a second copy of the book that Axis knows to be one, and the covers and other small files left in its "
		"folder, go to the recycle folder of the disk, and a folder left empty is removed. A file that it cannot "
		"match, a second copy that it does not know to be one, and a locked or broken "
		"file, stay here, and Axis lists them on this page.", dest_ok ? axis_db_result_get_text(f, row, 5) :
		"the folder chosen below") :
		g_strdup_printf("Put book files here, or folders of them. Axis takes each file once it stops changing, "
		"checks it, finds its book, and moves it into %s. A file that it cannot match, a second file of a book, and "
		"a locked or broken file stay here, and Axis lists them on this page. With Clean up after filing off, Axis "
		"moves nothing else out of this folder, and removes no folder: only a file you delete on this page goes, "
		"to the recycle folder of the disk.", dest_ok ? axis_db_result_get_text(f, row, 5) :
		"the folder chosen below");
	ADD(card, axis_web_storage_text(NULL, does));
	if (!dest_ok)
		ADD(card, axis_web_storage_text("notice notice-warning", "Choose where this folder's books are filed: until "
			"then, Axis checks and identifies the files put here, but moves none of them."));
	else if (row_bool(f, row, 7))
		ADD(card, axis_web_storage_text("help", "The folder's disk is not the destination's, so Axis copies each "
			"file, checks the copy, and then removes the file here."));
	{
		g_autofree gchar *looked_text = axis_web_storage_format_time(looked, "not yet");
		g_autofree gchar *status = g_strdup_printf("Last looked at: %s. Files settling (waiting to stop changing): "
			"%" G_GINT64_FORMAT ". Other files here that are not books, such as covers and .opf files: %"
			G_GINT64_FORMAT ".", looked_text, row_int(f, row, 11), row_int(f, row, 12));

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
	ADD(form, axis_web_storage_checkbox_full(cleanup_box, "Clean up after filing", "cleanup", FALSE, cleanup));
	cleanup_help = g_strdup_printf("Once a book's file is filed, Axis moves a second copy of the same book (the same "
		"file again, or a format the profile names after the filed one) to the recycle folder, wherever it is in "
		"this folder, and files the format the profile names first when one drop holds several. It goes only while "
		"Axis sees the book's file on its disk and knows the copy to be a copy of it: the same bytes, or the same "
		"title, author and language that the file gives inside it, and not clearly longer; any other waits for you, "
		"and its card says why. A second copy of a better format than the filed file waits for you too, since Axis "
		"never replaces a book's file by itself. When "
		"no book file is left in the folder that held a filed or removed book, Axis moves the small files that go "
		"with a book from that folder and the folders below it (images, .opf, .nfo, .url, .sfv, .md5, .nzb and "
		".torrent files, .txt files of 64 KiB at most, Thumbs.db, .DS_Store, desktop.ini and a Mac's ._ files, each "
		"20 MiB at most) to the recycle folder too, then removes the folders it emptied, and each folder above them "
		"that is empty then, never this folder itself. Axis leaves a folder as it is while anything in it is still "
		"being written or changed within the settle time. Covers and other small files at the top of this folder, "
		"and in a folder above a book's folder, stay. A folder whose book files are gone, and that has been empty "
		"for a day, is removed; an empty folder that never held a book file stays. The recycle folder is "
		".axis-recycle at the top of the disk, and Axis deletes each file from there %s. What always stays: a file "
		"that waits for you, settles or was dismissed, an archive, a file Axis does not know, a larger file, and "
		"the folders that hold any of them.", when);
	ADD(form, axis_web_storage_text("help", cleanup_help));
	ADD(form, submit_button("Save", "button-primary"));
	ADD(card, form);
	return card;
}

/* @text of at most @max characters, "..." at its end when it is cut. */
static gchar *
shortened(
	const gchar *text,
	glong        max
){
	g_autofree gchar *cut = NULL;

	if (g_utf8_strlen(text, -1) <= max)
		return g_strdup(text);
	cut = axis_books_cut_text(text, max - 3);
	return g_strdup_printf("%s...", g_strchomp(cut));
}

/* What the file at @row is, for its card's heading: "\"The Saltmere Ledger\"
 * by Ann Example", as it says it is; its own name when it gives no title. */
static gchar *
card_heading(
	AxisDbResult *items,
	guint         row
){
	const gchar *title = axis_db_result_get_text(items, row, 10);
	const gchar *authors = axis_db_result_get_text(items, row, 11);
	const gchar *path = axis_db_result_get_text(items, row, 3);
	g_autofree gchar *short_title = NULL;
	g_autofree gchar *short_authors = NULL;
	const gchar *slash;

	if (title == NULL) {
		slash = strrchr(path, '/');
		return shown_path(slash != NULL ? slash + 1 : path);
	}
	short_title = shortened(title, HEADING_TITLE);
	short_authors = authors != NULL ? shortened(authors, HEADING_AUTHORS) : NULL;
	return axis_books_said_label(short_title, short_authors);
}

/* "EPUB, 1.2 MiB, about 900 pages, ISBN 9780000000026.": what is known of the
 * file besides, in a line. */
static gchar *
card_facts(
	AxisDbResult *items,
	guint         row
){
	const gchar *title = axis_db_result_get_text(items, row, 10);
	const gchar *authors = axis_db_result_get_text(items, row, 11);
	const gchar *isbn = axis_db_result_get_text(items, row, 12);
	const gchar *format_name = axis_db_result_get_text(items, row, 9);
	g_autofree gchar *size = g_format_size_full((guint64)row_int(items, row, 8), G_FORMAT_SIZE_IEC_UNITS);
	g_autoptr(GString) text = g_string_new(NULL);
	guint pages = (guint)CLAMP(row_int(items, row, 18), 0, AXIS_BOOK_FILE_MAX_PAGES);
	AxisBookFormat format = AXIS_BOOK_FORMAT_NONE;

	if (format_name != NULL)
		(void)axis_book_format_from_name(format_name, &format);
	g_string_append_printf(text, "%s, %s", format != AXIS_BOOK_FORMAT_NONE ? axis_book_format_label(format) :
		"A book file", size);
	if (pages > 0) {
		g_autofree gchar *count = axis_web_format_count(pages);

		g_string_append_printf(text, ", about %s pages", count);
	}
	if (isbn != NULL)
		g_string_append_printf(text, ", ISBN %s", isbn);
	g_string_append_c(text, '.');
	/* (A PDF is not asked for its title.) */
	if (title == NULL && row_bool(items, row, 15) && format != AXIS_BOOK_FORMAT_PDF) {
		g_autofree gchar *by = authors != NULL ? shortened(authors, HEADING_AUTHORS) : NULL;

		g_string_append_printf(text, " The file gives no title%s%s.", by != NULL ? ", only its author, " : "",
			by != NULL ? by : "");
	}
	if (pages >= LONG_PAGES)
		g_string_append(text, " That is long for one novel: it may hold several books.");
	return g_string_free(g_steal_pointer(&text), FALSE);
}

/* The first entries of the file's contents (@json, nullable), closed until a
 * person opens them; %NULL for none. */
static HtmxNode *
card_contents(const gchar *json)
{
	g_autoptr(JsonParser) parser = json_parser_new();
	JsonArray *list;
	HtmxDetails *details;
	HtmxSummary *summary;
	HtmxUl *ul;
	guint n;
	guint i;

	if (json == NULL || !json_parser_load_from_data(parser, json, -1, NULL) ||
	    !JSON_NODE_HOLDS_ARRAY(json_parser_get_root(parser)))
		return NULL;
	list = json_node_get_array(json_parser_get_root(parser));
	n = MIN(json_array_get_length(list), AXIS_BOOK_FILE_MAX_CONTENTS);
	if (n == 0)
		return NULL;
	details = htmx_details_new();
	summary = htmx_summary_new();
	ul = htmx_ul_new();
	htmx_element_add_class(HTMX_ELEMENT(details), "import-inside");
	htmx_node_set_text_content(HTMX_NODE(summary), "What is in it");
	ADD(details, summary);
	for (i = 0; i < n; i++) {
		const gchar *entry = json_array_get_string_element(list, i);

		if (entry != NULL)
			ADD(ul, text_node(HTMX_NODE(htmx_li_new()), NULL, entry));
	}
	ADD(details, ul);
	if (n == AXIS_BOOK_FILE_MAX_CONTENTS)
		ADD(details, axis_web_storage_text("help", "These are the first entries of its contents. There may be more."));
	return HTMX_NODE(details);
}

static const gchar *
why_words(AxisBooksWhy why)
{
	switch (why) {
	case AXIS_BOOKS_WHY_ISBN:
		return "The ISBN in the file is this book's.";
	case AXIS_BOOKS_WHY_TITLE:
		return "It has the file's title.";
	case AXIS_BOOKS_WHY_BOTH:
		return "It holds both books that the file's title names.";
	case AXIS_BOOKS_WHY_SLIP:
		return "Its title differs from the file's by a letter or two.";
	case AXIS_BOOKS_WHY_NAME:
		return "The file's name gives it.";
	case AXIS_BOOKS_WHY_FOLDERS:
		return "The names of the file's folders give it.";
	case AXIS_BOOKS_WHY_SEARCH:
	default:
		return "A search for what the file says finds it.";
	}
}

/* "an EPUB and a MOBI", for "epub,mobi"; "no file" for none. */
static gchar *
formats_words(const gchar *formats)
{
	g_auto(GStrv) names = g_strsplit(formats != NULL ? formats : "", ",", -1);
	g_autoptr(GString) text = g_string_new(NULL);
	guint n = g_strv_length(names);
	guint i;

	if (formats == NULL || n == 0)
		return g_strdup("no file");
	for (i = 0; i < n; i++) {
		AxisBookFormat format = AXIS_BOOK_FORMAT_NONE;
		const gchar *label = axis_book_format_from_name(names[i], &format) ? axis_book_format_label(format) : names[i];

		g_string_append_printf(text, "%s%s %s", i == 0 ? "" : i + 1 == n ? " and " : ", ",
			strchr("AE", label[0]) != NULL ? "an" : "a", label);
	}
	return g_string_free(g_steal_pointer(&text), FALSE);
}

/* Why the book of the row @offer of @work's offers is offered for the file at
 * @row, and what tells it from the next: "It has the file's title. From 2014;
 * Saltmere Cycle, book 3; in Books, with an EPUB." */
static gchar *
offer_words(
	PageWork *work,
	guint     row,
	guint     offer
){
	AxisDbResult *items = work->items;
	AxisDbResult *offers = work->offers;
	const gchar *series = axis_db_result_get_text(offers, offer, 4);
	const gchar *position = axis_db_result_get_text(offers, offer, 5);
	g_autoptr(GString) text = g_string_new(NULL);
	gint year = (gint)row_int(offers, offer, 3);
	gboolean first = TRUE;
	AxisBooksSaid said;

	memset(&said, 0, sizeof(said));
	said.title = axis_db_result_get_text(items, row, 10);
	said.authors = axis_db_result_get_text(items, row, 11);
	said.isbn = axis_db_result_get_text(items, row, 12);
	said.path = axis_db_result_get_text(items, row, 3);
	said.use_folders = TRUE;
	g_string_append(text, why_words(axis_books_why_offered(&said, axis_db_result_get_text(offers, offer, 2),
		row_bool(offers, offer, 6))));
	if (year > 0) {
		g_string_append_printf(text, " From %d", year);
		first = FALSE;
	}
	if (series != NULL) {
		g_string_append_printf(text, "%s%s", first ? " " : "; ", series);
		if (position != NULL)
			g_string_append_printf(text, ", %s %s", strchr(position, '-') != NULL ? "books" : "book", position);
		first = FALSE;
	}
	if (row_bool(offers, offer, 7)) {
		g_autofree gchar *formats = formats_words(axis_db_result_get_text(offers, offer, 8));

		g_string_append_printf(text, "%s Books, with %s", first ? " In" : "; in", formats);
		first = FALSE;
	}
	if (!first)
		g_string_append_c(text, '.');
	return g_string_free(g_steal_pointer(&text), FALSE);
}

/* The candidates of an item that more than one book fits, or the one book
 * that waits to be added: a button each, why it is offered, and what tells it
 * from the next. */
static void
add_candidates(
	HtmxRequest *request,
	PageWork    *work,
	guint        row,
	HtmxNode    *row_node
){
	g_autoptr(JsonParser) parser = json_parser_new();
	gint64 item_id = row_int(work->items, row, 0);
	const gchar *json = axis_db_result_get_text(work->items, row, 14);
	g_autofree gchar *action = g_strdup_printf(AXIS_BOOKS_IMPORT_FOLDER_PATH "/%" G_GINT64_FORMAT "/choose", item_id);
	JsonArray *list;
	HtmxUl *ul;
	guint i;

	if (json == NULL || !json_parser_load_from_data(parser, json, -1, NULL) ||
	    !JSON_NODE_HOLDS_ARRAY(json_parser_get_root(parser)))
		return;
	list = json_node_get_array(json_parser_get_root(parser));
	if (json_array_get_length(list) == 0)
		return;
	ul = htmx_ul_new();
	htmx_element_add_class(HTMX_ELEMENT(ul), "import-offers");
	for (i = 0; i < json_array_get_length(list) && i < 10; i++) {
		JsonObject *o = json_array_get_object_element(list, i);
		g_autofree gchar *value = NULL;
		g_autofree gchar *key = NULL;
		HtmxLi *li;
		HtmxForm *form;
		HtmxInput *hidden;
		guint offer;

		if (o == NULL || !json_object_has_member(o, "t") || !json_object_has_member(o, "l"))
			continue;
		li = htmx_li_new();
		hidden = htmx_input_new(HTMX_INPUT_HIDDEN);
		value = g_strdup_printf("%" G_GINT64_FORMAT, json_object_get_int_member(o, "t"));
		form = post_form(request, action);
		ADD(form, text_node(HTMX_NODE(htmx_span_new()), NULL, json_object_get_string_member(o, "l")));
		htmx_input_set_name(hidden, "title");
		htmx_input_set_value(hidden, value);
		ADD(form, hidden);
		ADD(form, submit_button("File it as this book", "button-small"));
		ADD(li, form);
		key = offer_key(item_id, json_object_get_int_member(o, "t"));
		offer = GPOINTER_TO_UINT(g_hash_table_lookup(work->offer_rows, key));
		if (offer > 0) {
			g_autofree gchar *words = offer_words(work, row, offer - 1);

			ADD(li, axis_web_storage_text("help", words));
		}
		ADD(ul, li);
	}
	ADD(row_node, ul);
}

/* Whether the import of the file at @row can end another way when it is
 * tried again as it is.  Not for a file whose own bytes decide (locked, not
 * what its name says, too small): Axis reads it again by itself once it
 * changes.  Not while its folder has none to file books into, for choosing
 * one tries it, nor for one not read yet.  Not for one that says nothing of
 * itself and whose name and folders name no book: there is nothing to look
 * for.  A second copy only when its book has no file any more, or its file
 * waits in an ingest folder; while the book has one, the answer is the same,
 * and Force import is what a person may want.  The rest depends on what may
 * change without the file: a disk that did not read it, the profile, the
 * details provider, the books that Axis has, the disk and its folders. */
static gboolean
retry_helps(
	AxisDbResult *items,
	guint         row
){
	static const gchar *const never[] = { "locked", "not_format", "too_small", "no_destination", "too_many", NULL };
	const gchar *state = axis_db_result_get_text(items, row, 5);
	const gchar *reason = axis_db_result_get_text(items, row, 6);

	if (g_strcmp0(axis_db_result_get_text(items, row, 4), "book") != 0 ||
	    (reason != NULL && g_strv_contains(never, reason)))
		return FALSE;
	if (g_strcmp0(state, "duplicate") == 0)
		return !row_bool(items, row, 17);
	if (g_strcmp0(reason, "no_book") == 0 && axis_db_result_get_text(items, row, 10) == NULL &&
	    axis_db_result_get_text(items, row, 12) == NULL)
		return axis_books_path_names_book(axis_db_result_get_text(items, row, 3), axis_db_result_get_text(items, row, 11));
	return TRUE;
}

/* Whether the file at @row is a second copy that a person may have filed in
 * place of its book's files. */
static gboolean
force_offered(
	AxisDbResult *items,
	guint         row
){
	const gchar *reason = axis_db_result_get_text(items, row, 6);

	return g_strcmp0(axis_db_result_get_text(items, row, 4), "book") == 0 &&
		g_strcmp0(axis_db_result_get_text(items, row, 5), "duplicate") == 0 &&
		axis_db_result_get_text(items, row, 16) == NULL && row_int(items, row, 13) > 0 && row_bool(items, row, 17) &&
		(g_strcmp0(reason, "better_format") == 0 || g_strcmp0(reason, "has_file") == 0 ||
		 g_strcmp0(reason, AXIS_BOOKS_IMPORT_FORCE_FAILED) == 0);
}

/* Whether the file at @row can be deleted by hand: one that waits for a
 * person, and that Axis is not moving. */
static gboolean
delete_offered(
	AxisDbResult *items,
	guint         row
){
	static const gchar *const states[] = { "waiting", "duplicate", "refused", NULL };
	const gchar *state = axis_db_result_get_text(items, row, 5);

	return g_strcmp0(axis_db_result_get_text(items, row, 4), "book") == 0 && state != NULL &&
		g_strv_contains(states, state) && axis_db_result_get_text(items, row, 16) == NULL;
}

/* What the buttons of the cards below do, said once for all of them: Dismiss
 * for each, and Delete this file and Force import where a card has one. */
static HtmxNode *
buttons_help(AxisDbResult *items)
{
	g_autofree gchar *text = NULL;
	gboolean deletable = FALSE;
	gboolean force = FALSE;
	guint i;

	for (i = 0; i < axis_db_result_get_n_rows(items); i++) {
		deletable = deletable || delete_offered(items, i);
		force = force || force_offered(items, i);
	}
	text = g_strconcat("Dismiss leaves the file where it is, and Axis does not look at it again while it stays as it "
		"is.", deletable ? " Delete this file asks first, then moves the file to the recycle folder of its disk." : "",
		force ? " Force import asks first, then files this file in place of the file that its book has, which goes to "
		"the recycle folder of its disk." : "", NULL);
	return axis_web_storage_text("help", text);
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
	gboolean book = g_strcmp0(kind, "book") == 0;
	/* A held file is in the work area or, a copy, in the Books folder; a done
	 * one whose claimed file Axis kept is in the work area: no button for any,
	 * for Axis neither moves nor forgets it until a person has. */
	gboolean kept = g_strcmp0(state, "held") == 0 ||
		(axis_db_result_get_text(items, row, 16) != NULL && g_strcmp0(state, "done") == 0);
	g_autofree gchar *row_id = g_strdup_printf("item-%" G_GINT64_FORMAT, id);
	g_autofree gchar *shown = shown_path(axis_db_result_get_text(items, row, 3));
	g_autofree gchar *title = book ? card_heading(items, row) : g_strdup(shown);
	g_autofree gchar *facts = book ? card_facts(items, row) : g_strdup_printf("In the import folder %s.",
		axis_db_result_get_text(items, row, 2));
	g_autofree gchar *base = g_strdup_printf(AXIS_BOOKS_IMPORT_FOLDER_PATH "/%" G_GINT64_FORMAT, id);
	g_autofree gchar *retry = g_strdup_printf("%s/retry", base);
	g_autofree gchar *dismiss = g_strdup_printf("%s/dismiss", base);
	g_autofree gchar *choose = g_strdup_printf("%s/choose", base);
	g_autofree gchar *delete_href = g_strdup_printf("%s/delete", base);
	g_autofree gchar *force_href = g_strdup_printf("%s/force", base);
	HtmxDiv *node = htmx_div_new();
	HtmxNode *contents = book ? card_contents(axis_db_result_get_text(items, row, 19)) : NULL;
	AxisWebActionRow *actions;

	htmx_element_set_id(HTMX_ELEMENT(node), row_id);
	htmx_element_add_class(HTMX_ELEMENT(node), "card");
	htmx_element_add_class(HTMX_ELEMENT(node), "import-item");
	ADD(node, heading(3, title));
	ADD(node, axis_web_storage_text("help", facts));
	if (axis_db_result_get_text(items, row, 7) != NULL)
		ADD(node, axis_web_storage_text((g_strcmp0(state, "refused") == 0 && book) || kept ? "notice notice-warning" :
			NULL, axis_db_result_get_text(items, row, 7)));
	if (contents != NULL)
		ADD(node, contents);
	if (g_strcmp0(reason, "several") == 0 || g_strcmp0(reason, "not_added") == 0 ||
	    g_strcmp0(reason, "isbn_differs") == 0 || g_strcmp0(reason, "folder_differs") == 0 ||
	    g_strcmp0(reason, "folder_alike") == 0)
		add_candidates(request, work, row, HTMX_NODE(node));
	if (book) {
		g_autofree gchar *where = g_strdup_printf("In the import folder %s: %s", axis_db_result_get_text(items, row, 2),
			shown);

		ADD(node, axis_web_storage_text("import-path", where));
	}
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
	/* A file being moved when its handling failed, or whose Force import
	 * waits (its text says for what): Axis takes it up again by itself, and
	 * nothing is offered meanwhile. */
	if (g_strcmp0(state, "placing") == 0)
		return HTMX_NODE(node);
	/* Its actions: what opens or changes it, what is done to it, and its
	 * deletion (a page that confirms) last and apart. */
	actions = axis_web_action_row_new(request);
	axis_web_action_row_set_small(actions);
	if (g_strcmp0(state, "duplicate") == 0 && row_int(items, row, 13) > 0) {
		g_autofree gchar *href = g_strdup_printf("/books/%" G_GINT64_FORMAT, row_int(items, row, 13));

		axis_web_action_row_link(actions, AXIS_WEB_ACTION_PLAIN, href, "Open the book");
	}
	if (book && row_bool(items, row, 15) && g_strcmp0(state, "refused") != 0 && g_strcmp0(state, "duplicate") != 0)
		axis_web_action_row_link(actions, AXIS_WEB_ACTION_PLAIN, choose, "Choose the book");
	if (force_offered(items, row))
		axis_web_action_row_link(actions, AXIS_WEB_ACTION_PLAIN, force_href, AXIS_BOOKS_IMPORT_FORCE_LABEL);
	else if (retry_helps(items, row))
		axis_web_action_row_post(actions, AXIS_WEB_ACTION_PLAIN, retry, AXIS_BOOKS_IMPORT_TRY_LABEL);
	axis_web_action_row_post(actions, AXIS_WEB_ACTION_PLAIN, dismiss, "Dismiss");
	if (delete_offered(items, row))
		axis_web_action_row_link(actions, AXIS_WEB_ACTION_DANGER, delete_href, "Delete this file");
	ADD(node, axis_web_action_row_end(actions));
	return HTMX_NODE(node);
}

/* One Delete for each kind of reason that more than one file of a folder
 * waits for: "Delete the 3 locked files". */
static HtmxNode *
bulk_deletes(PageWork *work)
{
	AxisDbResult *items = work->items;
	g_autoptr(GHashTable) counts = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
	g_autoptr(GPtrArray) order = g_ptr_array_new_with_free_func(g_free);
	AxisWebActionRow *row = NULL;
	guint i;

	for (i = 0; i < axis_db_result_get_n_rows(items); i++) {
		const gchar *state = axis_db_result_get_text(items, i, 5);
		const gchar *reason = axis_db_result_get_text(items, i, 6);
		gchar *key;
		gpointer n;

		if (g_strcmp0(axis_db_result_get_text(items, i, 4), "book") != 0 || !reason_valid(reason) ||
		    axis_db_result_get_text(items, i, 16) != NULL || (g_strcmp0(state, "waiting") != 0 &&
		    g_strcmp0(state, "duplicate") != 0 && g_strcmp0(state, "refused") != 0))
			continue;
		key = g_strdup_printf("%" G_GINT64_FORMAT " %s", row_int(items, i, 1), reason);
		n = g_hash_table_lookup(counts, key);
		if (n == NULL)
			g_ptr_array_add(order, g_strdup(key));
		g_hash_table_replace(counts, key, GUINT_TO_POINTER(GPOINTER_TO_UINT(n) + 1));
	}
	for (i = 0; i < order->len; i++) {
		const gchar *key = g_ptr_array_index(order, i);
		guint n = GPOINTER_TO_UINT(g_hash_table_lookup(counts, key));
		const gchar *reason = strchr(key, ' ') + 1;
		g_autofree gchar *what = NULL;
		g_autofree gchar *label = NULL;
		g_autofree gchar *href = NULL;

		if (n < 2)
			continue;
		if (row == NULL)
			row = axis_web_action_row_new(NULL);
		what = reason_count(reason, n);
		label = g_strdup_printf("Delete the %s", what);
		href = g_strdup_printf(AXIS_BOOKS_IMPORT_FOLDER_PATH "/folders/%.*s/delete?reason=%s",
			(gint)(strchr(key, ' ') - key), key, reason);
		/* Each goes to the page that confirms it. */
		axis_web_action_row_link(row, AXIS_WEB_ACTION_DANGER, href, label);
	}
	return row != NULL ? axis_web_action_row_end(row) : NULL;
}

/* What became of each file that the file @item_id was filed in place of (a
 * Force import). */
static void
add_replaced(
	HtmxNode     *card,
	AxisDbResult *replaced,
	gint64        item_id
){
	guint i;

	for (i = 0; i < axis_db_result_get_n_rows(replaced); i++) {
		const gchar *state = axis_db_result_get_text(replaced, i, 3);
		const gchar *note = axis_db_result_get_text(replaced, i, 4);
		const gchar *format_name = axis_db_result_get_text(replaced, i, 2);
		AxisBookFormat format = AXIS_BOOK_FORMAT_NONE;
		g_autofree gchar *shown = NULL;
		g_autofree gchar *what = NULL;
		g_autofree gchar *text = NULL;

		if (row_int(replaced, i, 0) != item_id)
			continue;
		if (format_name != NULL)
			(void)axis_book_format_from_name(format_name, &format);
		shown = shown_path(axis_db_result_get_text(replaced, i, 1));
		what = g_strdup_printf("In place of %s (%s)", shown, format != AXIS_BOOK_FORMAT_NONE ?
			axis_book_format_label(format) : "a book file");
		if (g_strcmp0(state, "recycled") == 0)
			text = g_strdup_printf("%s, which is in the recycle folder of its disk. The Duplicates page lists it under "
				"Recycled duplicates.", what);
		else if (g_strcmp0(state, "left") == 0)
			text = g_strdup_printf("%s, which Axis did not move to the recycle folder. %s", what, note != NULL ? note :
				"");
		else
			text = g_strdup_printf("%s, which Axis still has to move to the recycle folder of its disk.%s%s", what,
				note != NULL ? " " : "", note != NULL ? note : "");
		ADD(card, axis_web_storage_text(g_strcmp0(state, "recycled") == 0 ? "help" : "notice notice-warning", text));
	}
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
	notice = done_notice(request, work->retention_s);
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
		{
			HtmxNode *bulk = bulk_deletes(work);

			if (bulk != NULL) {
				ADD(card, axis_web_storage_text("help", "Delete all the files that wait for one reason, in one go: each "
					"button asks first, and lists the files."));
				ADD(card, bulk);
			}
		}
		if (n_waiting > 0)
			ADD(card, buttons_help(work->items));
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
			add_replaced(card, work->replaced, row_int(work->moved, i, 0));
		}
		ADD(content, card);
	}
	if (axis_db_result_get_n_rows(work->removed) > 0) {
		HtmxNode *card = axis_web_storage_card("Moved to the recycle folder");
		guint n = axis_db_result_get_n_rows(work->removed);

		htmx_element_set_id(HTMX_ELEMENT(card), "recycled");
		ADD(card, axis_web_storage_text("help", "What Axis moved out of the import folders and still keeps in the "
			"recycle folder of their disks: second copies of books that have a file, the small files left with a filed "
			"book, and the files deleted here. Axis deletes each one from there at the time shown. Until then you can "
			"take one back yourself: put it somewhere other than the import folder, since with Clean up after filing "
			"on, Axis removes a second copy put back there again."));
		for (i = 0; i < n; i++) {
			AxisDbResult *r = work->removed;
			const gchar *kind = axis_db_result_get_text(r, i, 3);
			const gchar *state = axis_db_result_get_text(r, i, 6);
			g_autofree gchar *shown = shown_path(axis_db_result_get_text(r, i, 2));
			g_autofree gchar *where = axis_db_result_get_text(r, i, 5) != NULL ?
				shown_path(axis_db_result_get_text(r, i, 5)) : NULL;
			g_autofree gchar *until = axis_web_storage_format_time(row_int(r, i, 7), "soon");
			g_autofree gchar *why = g_strcmp0(kind, "person") == 0 ? g_strdup_printf("deleted by %s",
				axis_db_result_get_text(r, i, 4) != NULL ? axis_db_result_get_text(r, i, 4) : "a person") :
				g_strdup(g_strcmp0(kind, "second_copy") == 0 ? "a second copy" : "left beside a filed book");
			g_autofree gchar *text = NULL;

			if (g_strcmp0(state, "kept") == 0)
				text = g_strdup_printf("%s, from %s (%s): in %s/%s until %s.", shown, axis_db_result_get_text(r, i, 1),
					why, axis_db_result_get_text(r, i, 8), where != NULL ? where : AXIS_VOLUME_RECYCLE_DIR, until);
			else if (g_strcmp0(state, "moving") == 0)
				text = g_strdup_printf("%s, from %s (%s): being moved.", shown, axis_db_result_get_text(r, i, 1), why);
			else
				text = g_strdup_printf("%s, from %s (%s): deleted from the recycle folder.", shown,
					axis_db_result_get_text(r, i, 1), why);
			ADD(card, axis_web_storage_text(NULL, text));
		}
		ADD(content, card);
	}
	if (n_passed > 0) {
		HtmxNode *card = axis_web_storage_card("Passed by");

		htmx_element_set_id(HTMX_ELEMENT(card), "passed");
		ADD(card, axis_web_storage_text("help", "Archives, links and the like: Axis does not take them, and they make "
			"no notice. Dismiss takes one off this list, and leaves the file where it is."));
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
	static const gchar *const headings[] = { "Not saved", "Not dismissed", "The import is not tried again",
		"Not chosen" };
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
		work->settings.cleanup = axis_web_storage_form_yes(request, "cleanup");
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
	/* With no search yet: the title that the file or its name gives, for its
	 * ISBN may be another book's (the reason that it waits). */
	if (work->query == NULL && !work->too_long) {
		g_autofree gchar *words = NULL;
		AxisBooksSaid said;

		memset(&said, 0, sizeof(said));
		said.path = axis_db_result_get_text(work->item, 0, 0);
		said.title = axis_db_result_get_text(work->item, 0, 2);
		said.authors = axis_db_result_get_text(work->item, 0, 3);
		said.isbn = axis_db_result_get_text(work->item, 0, 4);
		said.use_folders = TRUE;
		words = axis_books_search_words(&said);
		if (words != NULL)
			work->query = axis_meta_query_clean(words);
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

/* ── Delete ─────────────────────────────────────────────────────── */

/* The most files one delete takes (the page lists at most this many). */
#define MAX_DELETE AXIS_BOOKS_IMPORT_MAX_WAITING
/* The most bytes a file's id and five values take in a post. */
#define DELETE_FILE_BYTES 128

/* "dev:ino:size:mtime:ctime", the five values of a file as the page showed
 * them, from @files' row @row (columns 5 to 9). */
static gchar *
shown_values(
	AxisDbResult *files,
	guint         row
){
	return g_strdup_printf("%" G_GINT64_FORMAT ":%" G_GINT64_FORMAT ":%" G_GINT64_FORMAT ":%" G_GINT64_FORMAT ":%"
		G_GINT64_FORMAT, row_int(files, row, 5), row_int(files, row, 6), row_int(files, row, 7),
		row_int(files, row, 8), row_int(files, row, 9));
}

/* The five values of @parts[0] to @parts[4], as shown_values() wrote them. */
static gboolean
values_of(
	gchar *const          *parts,
	AxisImportWatchValues *values
){
	gint64 n[5];
	guint i;

	for (i = 0; i < 5; i++) {
		if (parts[i] == NULL || parts[i][0] == '\0' || strlen(parts[i]) > 20 ||
		    !g_ascii_string_to_signed(parts[i], 10, G_MININT64, G_MAXINT64, &n[i], NULL))
			return FALSE;
	}
	memset(values, 0, sizeof(*values));
	values->dev = (guint64)n[0];
	values->ino = (guint64)n[1];
	values->size = (guint64)n[2];
	values->mtime_ns = n[3];
	values->ctime_ns = n[4];
	return TRUE;
}

typedef struct
{
	gint64                  id;	/* the file, or 0 for the files of one reason */
	gint64                  root_id;	/* the import folder */
	gchar                  *reason;	/* the files', for the files of one reason */
	GArray                 *ids;	/* gint64: the files a post deletes */
	GArray                 *shown;	/* AxisImportWatchValues: each one's five values as the page showed them */
	gchar                  *user;
	gboolean                post;
	AxisDbResult           *folder;	/* name, volume path, cleanup */
	AxisDbResult           *files;	/* id, root_id, path, format, size, dev, inode, size, mtime, ctime */
	gint64                  retention_s;
	AxisBooksImportDeleted  deleted;
	GError                 *error;
} DeleteWork;

static void
delete_work_free(gpointer data)
{
	DeleteWork *work = data;

	g_free(work->reason);
	g_clear_pointer(&work->ids, g_array_unref);
	g_clear_pointer(&work->shown, g_array_unref);
	g_free(work->user);
	g_clear_pointer(&work->folder, axis_db_result_free);
	g_clear_pointer(&work->files, axis_db_result_free);
	axis_books_import_deleted_clear(&work->deleted);
	g_clear_error(&work->error);
	g_free(work);
}

static void
delete_run(
	AxisBooks *self,
	gpointer   data
){
	DeleteWork *work = data;
	g_autofree gchar *id = g_strdup_printf("%" G_GINT64_FORMAT, work->id);
	g_autofree gchar *root = g_strdup_printf("%" G_GINT64_FORMAT, work->root_id);
	const gchar *params[3];

	work->retention_s = axis_books_import_folder_retention(self);
	if (work->post) {
		(void)axis_books_import_items_delete(self, work->root_id, (const gint64 *)(gpointer)work->ids->data,
			(const AxisImportWatchValues *)(gpointer)work->shown->data, work->ids->len, work->reason, work->user,
			&work->deleted, &work->error);
		return;
	}
	/* A file that waits for a person, and its folder; or the files of one
	 * folder that wait for one reason. */
	params[0] = id;
	params[1] = root;
	params[2] = work->reason;
	if (!axis_db_pool_exec(self->pool, "SELECT i.id, i.root_id, i.path, i.format, i.size_bytes, i.dev, i.inode,"
	        " i.size_bytes, i.mtime_ns, i.ctime_ns FROM book_import_item i WHERE i.kind = 'book' AND i.state IN ('waiting', 'duplicate', 'refused')"
	        " AND i.claim_name IS NULL AND (CASE WHEN $1::bigint > 0 THEN i.id = $1::bigint"
	        "  ELSE i.root_id = $2::bigint AND i.reason = $3 END) ORDER BY i.path, i.id LIMIT 1000", 3, params,
	        &work->files, &work->error))
		return;
	if (axis_db_result_get_n_rows(work->files) > 0)
		work->root_id = row_int(work->files, 0, 1);
	g_free(root);
	root = g_strdup_printf("%" G_GINT64_FORMAT, work->root_id);
	params[0] = root;
	(void)axis_db_pool_exec(self->pool, "SELECT r.name, v.path, f.cleanup FROM library_root r"
		" JOIN volume v ON v.id = r.volume_id JOIN book_import_folder f ON f.root_id = r.id"
		" WHERE r.id = $1::bigint AND r.media_type = 'books' AND r.mode = 'import'", 1, params, &work->folder,
		&work->error);
}

/* The page that asks: which files go, where to, for how long, and that
 * nothing in the library changes. */
static HtmxResponse *
delete_page(
	HtmxRequest *request,
	DeleteWork  *work
){
	g_autoptr(HtmxDiv) content = htmx_div_new();
	g_autoptr(GString) ids = g_string_new(NULL);
	AxisDbResult *files = work->files;
	guint n = axis_db_result_get_n_rows(files);
	const gchar *folder = axis_db_result_get_text(work->folder, 0, 0);
	gboolean cleanup = row_bool(work->folder, 0, 2);
	g_autofree gchar *what = work->id > 0 ? g_strdup("this file") : reason_count(work->reason, n);
	g_autofree gchar *title = g_strdup_printf("Delete %s%s", work->id > 0 ? "" : "the ", what);
	g_autofree gchar *count = axis_web_count(n, "file", "files");
	g_autofree gchar *heading_text = g_strdup_printf("What is deleted: %s of the import folder %s", count, folder);
	g_autofree gchar *where = recycle_words(axis_db_result_get_text(work->folder, 0, 1), work->retention_s, n > 1);
	g_autofree gchar *action = work->id > 0 ?
		g_strdup_printf(AXIS_BOOKS_IMPORT_FOLDER_PATH "/%" G_GINT64_FORMAT "/delete", work->id) :
		g_strdup_printf(AXIS_BOOKS_IMPORT_FOLDER_PATH "/folders/%" G_GINT64_FORMAT "/delete", work->root_id);
	g_autofree gchar *back = work->id > 0 ? g_strdup_printf(AXIS_BOOKS_IMPORT_FOLDER_PATH "#item-%" G_GINT64_FORMAT,
		work->id) : g_strdup(AXIS_BOOKS_IMPORT_FOLDER_PATH "#waiting");
	g_autofree gchar *button = g_strdup_printf("Delete %s%s", work->id > 0 ? "" : "the ", what);
	HtmxNode *card = axis_web_storage_card(heading_text);
	HtmxUl *list = htmx_ul_new();
	HtmxForm *form = post_form(request, action);
	guint i;

	ADD(content, heading(1, title));
	for (i = 0; i < n; i++) {
		g_autofree gchar *shown = shown_path(axis_db_result_get_text(files, i, 2));
		g_autofree gchar *size = g_format_size_full((guint64)row_int(files, i, 4), G_FORMAT_SIZE_IEC_UNITS);
		g_autofree gchar *line = g_strdup_printf("%s (%s)", shown, size);

		ADD(list, htmx_li_new_with_text(line));
		/* (Each with the five values of the file shown: a file that is not
		 * that one when the delete comes stays.) */
		{
			g_autofree gchar *values = shown_values(files, i);

			g_string_append_printf(ids, "%s%" G_GINT64_FORMAT ":%s", i == 0 ? "" : ",", row_int(files, i, 0), values);
		}
	}
	ADD(card, list);
	ADD(card, axis_web_storage_text(work->retention_s > 0 ? NULL : "notice notice-warning", where));
	ADD(card, axis_web_storage_text(NULL, n > 1 ? "Nothing in your library changes: no book, book file or history "
		"of a book is touched, and these files are not blocked from coming back if you put them here again." :
		"Nothing in your library changes: no book, book file or history of a book is touched, and the file is not "
		"blocked from coming back if you put it here again."));
	if (cleanup)
		ADD(card, axis_web_storage_text("help", "Clean up after filing is on for this folder: once no book file is "
			"left in the folder that held a deleted file (below the top of the import folder), the covers and other "
			"small files that go with a book left in it go to the recycle folder too, and the folder is removed once "
			"it is empty."));
	ADD(content, card);
	{
		HtmxInput *hidden = htmx_input_new(HTMX_INPUT_HIDDEN);

		if (work->id > 0) {
			g_autofree gchar *root = g_strdup_printf("%" G_GINT64_FORMAT, work->root_id);
			g_autofree gchar *values = shown_values(files, 0);
			HtmxInput *file = htmx_input_new(HTMX_INPUT_HIDDEN);

			htmx_input_set_name(hidden, "folder");
			htmx_input_set_value(hidden, root);
			htmx_input_set_name(file, "file");
			htmx_input_set_value(file, values);
			ADD(form, file);
		} else {
			HtmxInput *reason = htmx_input_new(HTMX_INPUT_HIDDEN);

			htmx_input_set_name(reason, "reason");
			htmx_input_set_value(reason, work->reason);
			ADD(form, reason);
			htmx_input_set_name(hidden, "items");
			htmx_input_set_value(hidden, ids->str);
		}
		ADD(form, hidden);
	}
	ADD(form, submit_button(button, "button-danger"));
	ADD(form, axis_web_browser_link(back, n == 1 ? "Keep it" : "Keep them"));
	ADD(content, form);
	return axis_web_page_respond(request, title, HTMX_NODE(content));
}

static HtmxResponse *
delete_done(
	AxisBooks   *self,
	HtmxRequest *request,
	gpointer     data
){
	DeleteWork *work = data;
	const AxisBooksImportDeleted *d = &work->deleted;

	(void)self;
	if (work->error != NULL) {
		g_autofree gchar *message = NULL;

		if (work->error->domain != AXIS_BOOKS_ERROR)
			return axis_web_internal_error(request, work->error);
		message = g_strdup_printf("%c%s%s", g_ascii_toupper(work->error->message[0]), work->error->message + 1,
			g_str_has_suffix(work->error->message, ".") ? "" : ".");
		return axis_web_error_respond_link(request, work->error->code == AXIS_BOOKS_ERROR_NOT_FOUND ? 404 : 400,
			"Not deleted", message, AXIS_BOOKS_IMPORT_FOLDER_PATH, "Open the Import folder page");
	}
	if (!work->post) {
		if (axis_db_result_get_n_rows(work->folder) != 1 || axis_db_result_get_n_rows(work->files) == 0)
			return axis_web_error_respond_link(request, 404, "Not found", work->id > 0 ? "That file no longer waits in "
				"an import folder." : "No file waits for that reason in that import folder now.",
				AXIS_BOOKS_IMPORT_FOLDER_PATH, "Open the Import folder page");
		return delete_page(request, work);
	}
	axis_web_storage_audit(request, "import folder %" G_GINT64_FORMAT ": %u file(s) moved to the recycle folder, %u "
		"left", work->root_id, d->removed, d->changed + d->gone + d->not_waiting + d->failed);
	if (d->removed > 0 && d->changed + d->gone + d->not_waiting + d->failed == 0)
		return axis_web_place_redirect(request, AXIS_BOOKS_IMPORT_FOLDER_PATH, "deleted", "recycled");
	if (d->removed > 0)
		return axis_web_place_redirect(request, AXIS_BOOKS_IMPORT_FOLDER_PATH, "deleted-some", "waiting");
	return axis_web_place_redirect(request, AXIS_BOOKS_IMPORT_FOLDER_PATH, "not-deleted", "waiting");
}

/* GET: the page that asks; POST: the delete. */
static HtmxResponse *
start_delete(
	HtmxRequest *request,
	GHashTable  *params,
	gpointer     user_data,
	gboolean     one
){
	DeleteWork *work = g_new0(DeleteWork, 1);
	gint64 id = param_of(params, "id");

	work->post = htmx_request_get_method(request) == HTMX_METHOD_POST;
	work->user = g_strdup(axis_web_request_get_username(request));
	work->ids = g_array_new(FALSE, FALSE, sizeof(gint64));
	work->shown = g_array_new(FALSE, FALSE, sizeof(AxisImportWatchValues));
	if (id <= 0) {
		delete_work_free(work);
		return axis_web_error_respond(request, 404, "Not found", "There is no such file or folder.");
	}
	if (one) {
		work->id = id;
		if (work->post) {
			const gchar *file = htmx_request_get_form_value(request, "file");
			g_auto(GStrv) parts = file != NULL && strlen(file) <= DELETE_FILE_BYTES ? g_strsplit(file, ":", 6) : NULL;
			AxisImportWatchValues values;

			work->root_id = number_of(htmx_request_get_form_value(request, "folder"));
			if (parts != NULL && g_strv_length(parts) == 5 && values_of(parts, &values)) {
				g_array_append_val(work->ids, id);
				g_array_append_val(work->shown, values);
			}
		}
	} else {
		const gchar *reason = work->post ? htmx_request_get_form_value(request, "reason") :
			htmx_request_get_query_param(request, "reason");

		work->root_id = id;
		if (!reason_valid(reason)) {
			delete_work_free(work);
			return axis_web_error_respond(request, 400, "Not deleted", "Choose the files to delete.");
		}
		work->reason = g_strdup(reason);
		if (work->post) {
			const gchar *items = htmx_request_get_form_value(request, "items");
			g_auto(GStrv) parts = items != NULL && strlen(items) <= DELETE_FILE_BYTES * MAX_DELETE ?
				g_strsplit(items, ",", -1) : NULL;
			guint i;

			/* Each "id:dev:ino:size:mtime:ctime". */
			for (i = 0; parts != NULL && parts[i] != NULL && work->ids->len <= MAX_DELETE; i++) {
				g_auto(GStrv) fields = g_strsplit(parts[i], ":", 7);
				gint64 one_id = g_strv_length(fields) == 6 ? number_of(fields[0]) : -1;
				AxisImportWatchValues values;

				if (one_id <= 0 || !values_of(fields + 1, &values)) {
					g_array_set_size(work->ids, 0);
					break;
				}
				g_array_append_val(work->ids, one_id);
				g_array_append_val(work->shown, values);
			}
		}
	}
	if (work->post && (work->root_id <= 0 || work->ids->len == 0 || work->ids->len > MAX_DELETE)) {
		delete_work_free(work);
		return axis_web_error_respond(request, 400, "Not deleted", "Choose the files to delete.");
	}
	return axis_books_web_dispatch(user_data, request, delete_run, delete_done, work, delete_work_free);
}

static HtmxResponse *
handle_delete(HtmxRequest *request, GHashTable *params, gpointer user_data)
{
	return start_delete(request, params, user_data, TRUE);
}

static HtmxResponse *
handle_delete_reason(HtmxRequest *request, GHashTable *params, gpointer user_data)
{
	return start_delete(request, params, user_data, FALSE);
}

/* ── Force import ───────────────────────────────────────────────── */

/* The most bytes a file of the book takes in a post: its library_file row,
 * inode, size and two times. */
#define FORCE_FILE_BYTES 110

typedef struct
{
	gint64                  id;
	gboolean                post;
	gchar                  *user;
	AxisImportWatchValues   shown;	/* the file's, as the page showed it */
	gint64                  dest_root_id;	/* where the page said it is filed */
	GArray                 *olds;	/* AxisBooksImportOldShown: the book's files, as the page showed them */
	AxisBooksImportForce   *force;
	gint64                  retention_s;
	GError                 *error;
} ForceWork;

static void
force_work_free(gpointer data)
{
	ForceWork *work = data;

	g_free(work->user);
	g_clear_pointer(&work->olds, g_array_unref);
	g_clear_pointer(&work->force, axis_books_import_force_free);
	g_clear_error(&work->error);
	g_free(work);
}

static void
force_run(
	AxisBooks *self,
	gpointer   data
){
	ForceWork *work = data;

	work->retention_s = axis_books_import_folder_retention(self);
	if (work->post)
		(void)axis_books_import_item_force(self, work->id, &work->shown, work->dest_root_id,
			(const AxisBooksImportOldShown *)(gpointer)work->olds->data, work->olds->len, work->user, &work->error);
	else
		(void)axis_books_import_item_force_review(self, work->id, &work->force, &work->error);
}

/* "the MOBI file", "the 2 files it replaces": what the button recycles. */
static gchar *
recycled_words(const GPtrArray *olds)
{
	const AxisBooksImportOld *old = g_ptr_array_index(olds, 0);

	if (olds->len > 1)
		return g_strdup_printf("the %u files it replaces", olds->len);
	return g_strdup_printf("the %s file", old->format != AXIS_BOOK_FORMAT_NONE ? axis_book_format_label(old->format) :
		"old");
}

/* The other files that wait for the book (@force->others): which of them go
 * to the recycle folder once this one is filed, and which stay, and why. */
static void
add_others(
	HtmxDiv                    *content,
	const AxisBooksImportForce *force,
	gint64                      retention_s
){
	HtmxNode *card;
	guint going = 0;
	guint k;

	if (force->others->len == 0)
		return;
	card = axis_web_storage_card("What else waits for this book");
	for (k = 0; k < 2; k++) {
		HtmxUl *list = NULL;
		guint i;

		for (i = 0; i < force->others->len; i++) {
			const AxisBooksImportOther *other = g_ptr_array_index(force->others, i);
			g_autofree gchar *shown = NULL;
			g_autofree gchar *size = NULL;
			g_autofree gchar *line = NULL;

			if (other->recycled != (k == 0))
				continue;
			shown = shown_path(other->path);
			size = g_format_size_full(other->size, G_FORMAT_SIZE_IEC_UNITS);
			line = g_strdup_printf("%s (%s, %s), in the import folder %s%s", shown, other->format != AXIS_BOOK_FORMAT_NONE ?
				axis_book_format_label(other->format) : "a book file", size, other->folder_name, other->recycled ? "" :
				other->better ? ": the folder's format profile names its format before the new file's" :
				": Clean up after filing is off for that folder");
			if (list == NULL)
				list = htmx_ul_new();
			ADD(list, htmx_li_new_with_text(line));
			if (other->recycled)
				going++;
		}
		if (list == NULL)
			continue;
		if (k == 0) {
			g_autofree gchar *when = axis_import_retention_words(retention_s);
			g_autofree gchar *text = retention_s > 0 ? g_strdup_printf("Once the new file is filed, Axis takes %s for %s of "
				"the book, moves %s to the recycle folder of %s, and deletes %s from there %s. To keep %s, move %s out of the "
				"import folder first.", going > 1 ? "these files" : "this file", going > 1 ? "second copies" :
				"a second copy", going > 1 ? "them" : "it", going > 1 ? "their disks" : "its disk", going > 1 ? "them" :
				"it", when, going > 1 ? "one of them" : "it", going > 1 ? "that one" : "it") :
				g_strdup_printf("Once the new file is filed, Axis takes %s for %s of the book, and moves %s to the recycle "
				"folder of %s, which keeps nothing now (import.recycle_retention is 0): %s deleted for good at the next "
				"clean-up, within the hour, and cannot be brought back. To keep %s, move %s out of the import folder first.",
				going > 1 ? "these files" : "this file", going > 1 ? "second copies" : "a second copy", going > 1 ?
				"them" : "it", going > 1 ? "their disks" : "its disk", going > 1 ? "they are" : "it is", going > 1 ?
				"one of them" : "it", going > 1 ? "that one" : "it");

			ADD(card, list);
			ADD(card, axis_web_storage_text("notice notice-warning", text));
		} else {
			ADD(card, axis_web_storage_text(NULL, going > 0 ? "These stay in the import folder, and wait on:" :
				"These also wait for the book. They stay in the import folder, and wait on:"));
			ADD(card, list);
		}
	}
	ADD(content, card);
}

/* The page that asks: which file is filed, where and as what, which files
 * of the book it replaces, where those go and for how long, and what goes
 * with them. */
static HtmxResponse *
force_page(
	HtmxRequest *request,
	ForceWork   *work
){
	const AxisBooksImportForce *force = work->force;
	g_autoptr(HtmxDiv) content = htmx_div_new();
	g_autoptr(GString) values = g_string_new(NULL);
	g_autoptr(GHashTable) disks = g_hash_table_new(g_str_hash, g_str_equal);
	g_autoptr(GString) where = g_string_new(NULL);
	g_autofree gchar *action = g_strdup_printf(AXIS_BOOKS_IMPORT_FOLDER_PATH "/%" G_GINT64_FORMAT "/force", work->id);
	g_autofree gchar *back = g_strdup_printf(AXIS_BOOKS_IMPORT_FOLDER_PATH "#item-%" G_GINT64_FORMAT, work->id);
	g_autofree gchar *shown = shown_path(force->path);
	g_autofree gchar *size = g_format_size_full(force->values.size, G_FORMAT_SIZE_IEC_UNITS);
	g_autofree gchar *dest = shown_path(force->dest_path);
	g_autofree gchar *when = axis_import_retention_words(work->retention_s);
	g_autofree gchar *recycled = recycled_words(force->olds);
	g_autofree gchar *button = g_strdup_printf(AXIS_BOOKS_IMPORT_FORCE_LABEL ", and recycle %s", recycled);
	g_autofree gchar *filed = NULL;
	g_autofree gchar *goes = NULL;
	gboolean many = force->olds->len > 1;
	gboolean copied = FALSE;
	gboolean same_name = FALSE;
	guint places = 0;
	HtmxNode *card;
	HtmxUl *list;
	HtmxForm *form = post_form(request, action);
	guint i;

	ADD(content, heading(1, AXIS_BOOKS_IMPORT_FORCE_LABEL));
	ADD(content, axis_web_page_intro("Axis never replaces a book's file by itself. Here you can have it done for this "
		"one file."));

	card = axis_web_storage_card("What is filed");
	list = htmx_ul_new();
	filed = g_strdup_printf("%s (%s, %s), from the import folder %s", shown, axis_book_format_label(force->format), size,
		force->folder_name);
	ADD(list, htmx_li_new_with_text(filed));
	ADD(card, list);
	{
		g_autofree gchar *into = g_strdup_printf("Axis files it into %s as %s.", force->dest_name, dest);

		ADD(card, axis_web_storage_text(NULL, into));
	}
	if (force->worse != NULL)
		ADD(card, axis_web_storage_text("notice notice-warning", force->worse));
	ADD(content, card);

	card = axis_web_storage_card(many ? "What it replaces: every file that the book has" : "What it replaces");
	list = htmx_ul_new();
	for (i = 0; i < force->olds->len; i++) {
		const AxisBooksImportOld *old = g_ptr_array_index(force->olds, i);
		const gchar *disk = old->volume_path != NULL ? old->volume_path : "the disk's top";
		g_autofree gchar *old_shown = shown_path(old->rel_path);
		g_autofree gchar *old_size = g_format_size_full(old->size, G_FORMAT_SIZE_IEC_UNITS);
		g_autofree gchar *line = g_strdup_printf("%s (%s, %s), in %s", old_shown, old->format != AXIS_BOOK_FORMAT_NONE ?
			axis_book_format_label(old->format) : "a book file", old_size, old->root_name);

		ADD(list, htmx_li_new_with_text(line));
		copied = copied || old->copied;
		same_name = same_name || (old->root_id == force->dest_root_id && strcmp(old->rel_path, force->dest_path) == 0);
		places += old->places;
		if (g_hash_table_add(disks, (gpointer)disk))
			g_string_append_printf(where, "%s%s/" AXIS_VOLUME_RECYCLE_DIR, where->len > 0 ? ", " : "", disk);
		/* (Each as it was looked at now: one that is not that file when the
		 * answer comes stays, and so does everything else.) */
		g_string_append_printf(values, "%s%" G_GINT64_FORMAT ":%" G_GINT64_FORMAT ":%" G_GINT64_FORMAT ":%"
			G_GINT64_FORMAT ":%" G_GINT64_FORMAT, i == 0 ? "" : ",", old->file_id, (gint64)old->ino, (gint64)old->size,
			old->mtime_ns, old->ctime_ns);
	}
	ADD(card, list);
	if (work->retention_s > 0)
		goes = g_strdup_printf("Once the new file is filed, Axis moves %s to the recycle folder of %s (%s), and deletes "
			"%s from there %s. Until then you can put %s back: open Duplicates, then Recycled duplicates.%s",
			many ? "these files" : "this file", many ? "their disks" : "its disk", where->str, many ? "them" : "it", when,
			many ? "them" : "it", !same_name ? "" : many ? " The one that has the new file's name goes back only once "
			"that name is free." : " It has the new file's name, so it goes back only once that name is free.");
	else
		goes = g_strdup_printf("Once the new file is filed, Axis moves %s to the recycle folder of %s (%s), which keeps "
			"nothing now (import.recycle_retention is 0): %s deleted for good at the next clean-up, within the hour, and "
			"cannot be brought back.", many ? "these files" : "this file", many ? "their disks" : "its disk", where->str,
			many ? "they are" : "it is");
	ADD(card, axis_web_storage_text(work->retention_s > 0 ? NULL : "notice notice-warning", goes));
	if (copied)
		ADD(card, axis_web_storage_text(NULL, "The EPUB copy that Axis made for reading goes with the file it was made "
			"from."));
	if (places > 0) {
		g_autofree gchar *people = axis_web_count(places, "person has a place", "people have a place");
		g_autofree gchar *text = g_strdup_printf("%s kept in %s. Reading starts at the beginning of the new file.",
			people, many ? "these files" : "this file");

		ADD(card, axis_web_storage_text(NULL, text));
	}
	ADD(card, axis_web_storage_text("help", "The book stays in the library all the while: Axis searches for nothing, "
		"and the book's history says what replaced what. If one of these files changes before Axis gets to it, Axis "
		"replaces nothing, and the file waits on the Import folder page again."));
	ADD(content, card);
	add_others(content, force, work->retention_s);

	{
		g_autofree gchar *file = g_strdup_printf("%" G_GINT64_FORMAT ":%" G_GINT64_FORMAT ":%" G_GINT64_FORMAT ":%"
			G_GINT64_FORMAT ":%" G_GINT64_FORMAT, (gint64)force->values.dev, (gint64)force->values.ino,
			(gint64)force->values.size, force->values.mtime_ns, force->values.ctime_ns);
		g_autofree gchar *into = g_strdup_printf("%" G_GINT64_FORMAT, force->dest_root_id);
		const gchar *const names[] = { "file", "into", "replaces" };
		const gchar *const fields[] = { file, into, values->str };

		for (i = 0; i < G_N_ELEMENTS(names); i++) {
			HtmxInput *hidden = htmx_input_new(HTMX_INPUT_HIDDEN);

			htmx_input_set_name(hidden, names[i]);
			htmx_input_set_value(hidden, fields[i]);
			ADD(form, hidden);
		}
	}
	ADD(form, submit_button(button, "button-danger"));
	ADD(form, axis_web_browser_link(back, many ? "Keep the book's files" : "Keep the book's file"));
	ADD(content, form);
	return axis_web_page_respond(request, AXIS_BOOKS_IMPORT_FORCE_LABEL, HTMX_NODE(content));
}

static HtmxResponse *
force_done(
	AxisBooks   *self,
	HtmxRequest *request,
	gpointer     data
){
	ForceWork *work = data;

	(void)self;
	if (work->error != NULL) {
		g_autofree gchar *message = NULL;

		if (work->error->domain != AXIS_BOOKS_ERROR)
			return axis_web_internal_error(request, work->error);
		message = g_strdup_printf("%c%s%s", g_ascii_toupper(work->error->message[0]), work->error->message + 1,
			g_str_has_suffix(work->error->message, ".") ? "" : ".");
		return axis_web_error_respond_link(request, work->error->code == AXIS_BOOKS_ERROR_NOT_FOUND ? 404 : 400,
			"Nothing is replaced", message, AXIS_BOOKS_IMPORT_FOLDER_PATH, "Open the Import folder page");
	}
	if (!work->post)
		return force_page(request, work);
	axis_web_storage_audit(request, "import folder file %" G_GINT64_FORMAT ": its import forced in place of %u file(s) "
		"of its book", work->id, work->olds->len);
	return axis_web_place_redirect(request, AXIS_BOOKS_IMPORT_FOLDER_PATH, "forced", "moved");
}

/* GET: the page that asks; POST: a person's word. */
static HtmxResponse *
handle_force(HtmxRequest *request, GHashTable *params, gpointer user_data)
{
	ForceWork *work = g_new0(ForceWork, 1);

	work->post = htmx_request_get_method(request) == HTMX_METHOD_POST;
	work->id = param_of(params, "id");
	work->user = g_strdup(axis_web_request_get_username(request));
	work->olds = g_array_new(FALSE, FALSE, sizeof(AxisBooksImportOldShown));
	if (work->id <= 0) {
		force_work_free(work);
		return axis_web_error_respond(request, 404, "Not found", "There is no such file.");
	}
	if (work->post) {
		const gchar *file = htmx_request_get_form_value(request, "file");
		const gchar *replaces = htmx_request_get_form_value(request, "replaces");
		g_auto(GStrv) parts = file != NULL && strlen(file) <= DELETE_FILE_BYTES ? g_strsplit(file, ":", 6) : NULL;
		g_auto(GStrv) olds = replaces != NULL && replaces[0] != '\0' &&
			strlen(replaces) <= FORCE_FILE_BYTES * AXIS_BOOKS_IMPORT_MAX_REPLACED ? g_strsplit(replaces, ",", -1) : NULL;
		gboolean ok = parts != NULL && g_strv_length(parts) == 5 && values_of(parts, &work->shown);
		guint i;

		work->dest_root_id = number_of(htmx_request_get_form_value(request, "into"));
		/* Each "library file:inode:size:mtime:ctime". */
		for (i = 0; ok && olds != NULL && olds[i] != NULL; i++) {
			g_auto(GStrv) fields = g_strsplit(olds[i], ":", 6);
			AxisImportWatchValues values;
			AxisBooksImportOldShown old;

			ok = g_strv_length(fields) == 5 && values_of(fields, &values) && work->olds->len <
				AXIS_BOOKS_IMPORT_MAX_REPLACED;
			if (ok) {
				old.file_id = (gint64)values.dev;	/* (the first of the five is the library file's id) */
				old.ino = values.ino;
				old.size = values.size;
				old.mtime_ns = values.mtime_ns;
				old.ctime_ns = values.ctime_ns;
				g_array_append_val(work->olds, old);
			}
		}
		if (!ok || work->olds->len == 0 || work->dest_root_id <= 0) {
			force_work_free(work);
			return axis_web_error_respond_link(request, 400, "Nothing is replaced", "The form does not say which files "
				"it was about. Open " AXIS_BOOKS_IMPORT_FORCE_LABEL " again.", AXIS_BOOKS_IMPORT_FOLDER_PATH,
				"Open the Import folder page");
		}
	}
	return axis_books_web_dispatch(user_data, request, force_run, force_done, work, force_work_free);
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
	axis_web_route_full(web, HTMX_METHOD_GET, AXIS_BOOKS_IMPORT_FOLDER_PATH "/:id/delete", AXIS_WEB_ROUTE_ADMIN,
		handle_delete, self);
	axis_web_route_full(web, HTMX_METHOD_POST, AXIS_BOOKS_IMPORT_FOLDER_PATH "/:id/delete", AXIS_WEB_ROUTE_ADMIN,
		handle_delete, self);
	axis_web_route_full(web, HTMX_METHOD_GET, AXIS_BOOKS_IMPORT_FOLDER_PATH "/:id/force", AXIS_WEB_ROUTE_ADMIN,
		handle_force, self);
	axis_web_route_full(web, HTMX_METHOD_POST, AXIS_BOOKS_IMPORT_FOLDER_PATH "/:id/force", AXIS_WEB_ROUTE_ADMIN,
		handle_force, self);
	axis_web_route_full(web, HTMX_METHOD_GET, AXIS_BOOKS_IMPORT_FOLDER_PATH "/folders/:id/delete", AXIS_WEB_ROUTE_ADMIN,
		handle_delete_reason, self);
	axis_web_route_full(web, HTMX_METHOD_POST, AXIS_BOOKS_IMPORT_FOLDER_PATH "/folders/:id/delete",
		AXIS_WEB_ROUTE_ADMIN, handle_delete_reason, self);
	axis_web_route_full(web, HTMX_METHOD_GET, AXIS_BOOKS_IMPORT_FOLDER_PATH "/:id/choose", AXIS_WEB_ROUTE_ADMIN,
		handle_choose_page, self);
	axis_web_route_full(web, HTMX_METHOD_POST, AXIS_BOOKS_IMPORT_FOLDER_PATH "/:id/choose", AXIS_WEB_ROUTE_ADMIN,
		handle_choose, self);
}
