/*
 * axis-books-duplicates.c - the duplicates of books on the Duplicates page
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * (add-books-module, stage 3, task 5.2; design.md section 7, "Duplicates".)
 * Books' part of /duplicates (axis_web_add_duplicates_part()): the files of
 * one work, wherever Axis knows them, in a Books folder that Axis keeps, a
 * Calibre library that it reads, or an import folder that holds a second
 * file of a book.  Two files are one work's when they give an ISBN of the
 * same work (or are linked to it), or, when either gives none, when their
 * titles (without a leading article; a subtitle that one of them lacks is
 * no matter, two different subtitles are two books) and their first
 * authors fold to the same keys.  No probe is needed.
 *
 * Nothing here removes anything.  For a file in a Books folder that Axis
 * keeps, an administrator is offered the file's own deletion page
 * (/library/file/<id>/delete), which says what happens and asks for a word;
 * a file in a Calibre library is listed and never offered for removal; a
 * second file in an import folder is dismissed on the Import folder page.
 */

#include "modules/books/axis-books-private.h"

#include <string.h>

#include "core/axis-size.h"
#include "modules/books/axis-books-import-folder.h"
#include "web/axis-web-auth-private.h"
#include "web/axis-web-browser-private.h"
#include "web/axis-web-storage-private.h"
#include "web/axis-web-table.h"
#include "web/axis-web-action-row.h"

#define ADD axis_web_storage_add

/* At most so many groups, and so many files, are listed. */
#define GROUPS_SHOWN 300
#define FILES_SHOWN  3000

/* The files of the groups, by group (columns as in collect()). */
#define DUPLICATES_SQL \
	"WITH c AS (" \
	" SELECT 'kept'::text AS src, lf.id AS ref, r.name AS root_name, lf.rel_path AS path," \
	"  coalesce(d.format, bf.format) AS format, lf.size AS size," \
	"  coalesce(d.said_title, bf.said_title) AS said_title, coalesce(d.said_authors, bf.said_authors) AS said_authors," \
	"  coalesce(d.said_isbn, bf.said_isbn) AS said_isbn, d.title_key, d.subtitle_key, d.author_key," \
	"  coalesce(b.title_id, li.title_id, (SELECT e.title_id FROM meta_book_edition e" \
	"   WHERE e.isbn13 = coalesce(d.said_isbn, bf.said_isbn))) AS work, b.id AS book_id" \
	" FROM library_file lf JOIN library_root r ON r.id = lf.root_id" \
	" LEFT JOIN book_disk_file d ON d.file_id = lf.id" \
	" LEFT JOIN book_file bf ON bf.file_id = lf.id LEFT JOIN book b ON b.id = bf.book_id" \
	" LEFT JOIN library_identity_file lif ON lif.file_id = lf.id" \
	" LEFT JOIN library_identity li ON li.id = lif.identity_id AND li.state = 'linked'" \
	" WHERE r.media_type = 'books' AND r.mode = 'keep' AND lf.kind = 'book' AND lf.state = 'present'" \
	" UNION ALL" \
	" SELECT 'calibre', cb.id, r.name, cb.path," \
	"  (SELECT string_agg(upper(f->>'format'), ', ' ORDER BY f->>'format') FROM jsonb_array_elements(cb.files) f)," \
	"  (SELECT sum((f->>'size')::bigint) FROM jsonb_array_elements(cb.files) f)," \
	"  cb.said_title, cb.said_authors, cb.said_isbn, cb.title_key, cb.subtitle_key, cb.author_key," \
	"  coalesce(cb.title_id, (SELECT e.title_id FROM meta_book_edition e WHERE e.isbn13 = cb.said_isbn)), NULL::bigint" \
	" FROM book_calibre_book cb JOIN library_root r ON r.id = cb.root_id WHERE r.mode = 'calibre'" \
	" UNION ALL" \
	" SELECT 'import', i.id, r.name, i.path, i.format, i.size_bytes, i.said_title, i.said_authors, i.said_isbn," \
	"  NULL, NULL, NULL, b.title_id, b.id" \
	" FROM book_import_item i JOIN library_root r ON r.id = i.root_id JOIN book b ON b.id = i.book_id" \
	" WHERE i.state = 'duplicate')," \
	/* A title without a subtitle takes the one subtitle that the files of \
	 * its title and first author give, when they give only one; two \
	 * different subtitles are two books ("Saga: Book One", "Saga: Book \
	 * Two"). */ \
	" ks AS (SELECT title_key, author_key, count(DISTINCT subtitle_key) AS subs, min(subtitle_key) AS sub FROM c" \
	"  WHERE title_key IS NOT NULL AND subtitle_key IS NOT NULL GROUP BY title_key, author_key)," \
	" c2 AS (SELECT c.*, CASE WHEN c.title_key IS NULL THEN NULL WHEN c.subtitle_key IS NOT NULL THEN c.subtitle_key" \
	"   WHEN ks.subs = 1 THEN ks.sub ELSE '' END AS sk" \
	"  FROM c LEFT JOIN ks ON ks.title_key = c.title_key AND ks.author_key IS NOT DISTINCT FROM c.author_key)," \
	/* A file without a work joins the work that its keys name, when they \
	 * name only one. */ \
	" kw AS (SELECT title_key, sk, author_key, min(work) AS work, count(DISTINCT work) AS works FROM c2" \
	"  WHERE work IS NOT NULL AND title_key IS NOT NULL GROUP BY title_key, sk, author_key)," \
	" g AS (SELECT c2.*, CASE WHEN c2.work IS NOT NULL THEN 'w' || c2.work WHEN kw.works = 1 THEN 'w' || kw.work" \
	"   WHEN c2.title_key IS NOT NULL THEN 'k' || c2.title_key || '/' || c2.sk || '/' || coalesce(c2.author_key, '')" \
	"   END AS gk, coalesce(c2.work, CASE WHEN kw.works = 1 THEN kw.work END) AS group_work" \
	"  FROM c2 LEFT JOIN kw ON kw.title_key = c2.title_key AND kw.sk = c2.sk" \
	"   AND kw.author_key IS NOT DISTINCT FROM c2.author_key)," \
	" n AS (SELECT gk, count(*) AS files, bool_and(work IS NOT NULL AND said_isbn IS NOT NULL) AS all_isbn" \
	"  FROM g WHERE gk IS NOT NULL GROUP BY gk HAVING count(*) > 1 ORDER BY gk LIMIT " G_STRINGIFY(GROUPS_SHOWN) ")" \
	" SELECT g.gk, g.src, g.ref, g.root_name, g.path, g.format, coalesce(g.size, 0), g.said_title, g.said_authors," \
	"  g.said_isbn, coalesce(g.book_id, 0), n.files, g.work IS NOT NULL, n.all_isbn," \
	"  (SELECT t.title FROM meta_title t WHERE t.id = g.group_work)," \
	"  (SELECT a.name FROM meta_book_credit cr JOIN meta_book_author a ON a.id = cr.author_id" \
	"   WHERE cr.title_id = g.group_work ORDER BY cr.position LIMIT 1)" \
	" FROM g JOIN n ON n.gk = g.gk ORDER BY g.gk, g.src = 'calibre', g.src, g.path" \
	" LIMIT " G_STRINGIFY(FILES_SHOWN)

typedef struct
{
	AxisDbResult *rows;
	GError       *error;
} Figures;

static void
figures_free(gpointer data)
{
	Figures *figures = data;

	if (figures == NULL)
		return;
	g_clear_pointer(&figures->rows, axis_db_result_free);
	g_clear_error(&figures->error);
	g_free(figures);
}

gboolean
axis_books_duplicates_read(
	AxisBooks     *self,
	AxisDbResult **rows,
	GError       **error
){
	g_return_val_if_fail(self != NULL && rows != NULL, FALSE);

	*rows = NULL;
	return axis_db_pool_exec(self->pool, DUPLICATES_SQL, 0, NULL, rows, error);
}

/* (Worker thread.) */
static gpointer
collect(gpointer user_data)
{
	Figures *figures = g_new0(Figures, 1);

	(void)axis_books_duplicates_read(user_data, &figures->rows, &figures->error);
	return figures;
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

/* What a file says of itself, in one line. */
static gchar *
said_text(
	AxisDbResult *rows,
	guint         row
){
	const gchar *title = axis_db_result_get_text(rows, row, 7);
	const gchar *authors = axis_db_result_get_text(rows, row, 8);
	const gchar *isbn = axis_db_result_get_text(rows, row, 9);
	g_autofree gchar *label = title != NULL || authors != NULL ? axis_books_said_label(title, authors) : NULL;

	if (label != NULL && isbn != NULL)
		return g_strdup_printf("%s, ISBN %s", label, isbn);
	if (label != NULL)
		return g_steal_pointer(&label);
	if (isbn != NULL)
		return g_strdup_printf("ISBN %s", isbn);
	return g_strdup("Nothing of its title, authors or ISBN");
}

/* Where the file is, and what may be done with it. */
static void
place_and_action(
	AxisDbResult  *rows,
	guint          row,
	gboolean       admin,
	HtmxTd        *where,
	HtmxTd        *action
){
	const gchar *src = axis_db_result_get_text(rows, row, 1);
	const gchar *root = axis_db_result_get_text(rows, row, 3);
	gint64 ref = row_int(rows, row, 2);
	gint64 book = row_int(rows, row, 10);
	g_autofree gchar *in = NULL;

	ADD(where, axis_web_browser_name_node(axis_db_result_get_text(rows, row, 4)));
	if (g_strcmp0(src, "calibre") == 0) {
		in = g_strdup_printf("In the Calibre library %s, which Axis only reads.", root);
		ADD(where, axis_web_storage_text("range-detail", in));
		ADD(action, axis_web_storage_text(NULL, "Never removed by Axis: Calibre keeps it."));
		return;
	}
	if (g_strcmp0(src, "import") == 0) {
		g_autofree gchar *href = g_strdup_printf(AXIS_BOOKS_IMPORT_FOLDER_PATH "#item-%" G_GINT64_FORMAT, ref);

		in = g_strdup_printf("In the import folder %s: a second file of its book, left where it is.", root);
		ADD(where, axis_web_storage_text("range-detail", in));
		if (admin)
			ADD(action, axis_web_browser_link(href, "Open it on the Import folder page"));
		return;
	}
	in = g_strdup_printf("In %s, a Books folder that Axis keeps%s", root, book > 0 ? "; the file of a book Axis "
		"manages." : ".");
	ADD(where, axis_web_storage_text("range-detail", in));
	if (admin) {
		g_autofree gchar *href = g_strdup_printf("/library/file/%" G_GINT64_FORMAT "/delete", ref);

		/* Its page confirms: drawn as what deletes. */
		ADD(action, axis_web_action_link_new(AXIS_WEB_ACTION_DANGER, href, "Delete this file"));
	}
}

static HtmxNode *
group_card(
	AxisDbResult *rows,
	guint         first,
	guint         end,
	gboolean      admin
){
	static const AxisWebColumn columns[] = {
		{ "File", AXIS_WEB_COL_WIDE },
		{ "Format", AXIS_WEB_COL_TEXT },
		{ "Size", AXIS_WEB_COL_SIZE },
		{ "What it says", AXIS_WEB_COL_WIDE },
		{ "", AXIS_WEB_COL_TEXT },
		{ NULL, 0 }
	};
	const gchar *work_title = axis_db_result_get_text(rows, first, 14);
	const gchar *work_by = axis_db_result_get_text(rows, first, 15);
	g_autofree gchar *label = work_title != NULL ? (work_by != NULL ? g_strdup_printf("%s by %s", work_title,
		work_by) : g_strdup(work_title)) : said_text(rows, first);
	g_autofree gchar *table_id = g_strdup_printf("duplicates-books-%u", first);
	g_autofree gchar *summary = NULL;
	gboolean by_isbn = row_bool(rows, first, 13);
	HtmxNode *card = axis_web_storage_card(label);
	HtmxNode *table = axis_web_table_new(table_id, columns);
	HtmxTbody *body = htmx_tbody_new();
	gint64 book = 0;
	guint i;

	summary = g_strdup_printf("%" G_GINT64_FORMAT " files of one work, %s.", row_int(rows, first, 11), by_isbn ?
		"each by an ISBN of an edition of it" : "by their titles and their first authors, or the "
		"work a file is linked to");
	ADD(card, axis_web_storage_text(NULL, summary));
	for (i = first; i < end; i++) {
		g_autofree gchar *size = axis_size_format((guint64)MAX(row_int(rows, i, 6), 0));
		g_autofree gchar *said = said_text(rows, i);
		const gchar *format = axis_db_result_get_text(rows, i, 5);
		g_autofree gchar *format_shown = format != NULL ? g_ascii_strup(format, -1) : g_strdup("No book file");
		HtmxTr *tr = htmx_tr_new();
		HtmxTd *where = htmx_td_new();
		HtmxTd *action = htmx_td_new();

		place_and_action(rows, i, admin, where, action);
		ADD(tr, where);
		ADD(tr, htmx_td_new_with_text(format_shown));
		ADD(tr, htmx_td_new_with_text(size));
		ADD(tr, htmx_td_new_with_text(said));
		ADD(tr, action);
		ADD(body, tr);
		if (book == 0)
			book = row_int(rows, i, 10);
	}
	ADD(table, body);
	ADD(card, table);
	if (book > 0) {
		g_autofree gchar *href = g_strdup_printf("/books/%" G_GINT64_FORMAT, book);
		HtmxDiv *links = htmx_div_new();

		htmx_element_add_class(HTMX_ELEMENT(links), "actions");
		ADD(links, axis_web_browser_link(href, "Open the book"));
		ADD(card, links);
	}
	return card;
}

/* (Main loop.) */
static HtmxNode *
render(
	HtmxRequest *request,
	gpointer     data,
	gpointer     user_data
){
	Figures *figures = data;
	HtmxDiv *part = htmx_div_new();
	HtmxHeading *h2 = htmx_h2_new();
	gboolean admin = axis_web_request_is_admin(request);
	guint n;
	guint first = 0;
	guint i;

	(void)user_data;
	htmx_element_set_id(HTMX_ELEMENT(part), "books");
	htmx_node_set_text_content(HTMX_NODE(h2), "Books");
	ADD(part, h2);
	ADD(part, axis_web_storage_text(NULL, "Files of one work, wherever Axis knows them: in a Books folder that Axis "
		"keeps, in a Calibre library that it reads, and a second file of a book in an import folder. Two files are one "
		"work's when they give an ISBN of an edition of the same work, or, when one gives none, when their titles "
		"and their first authors are the same (a subtitle that one of them lacks is no matter; two different "
		"subtitles are two books). Axis removes nothing by itself. Delete this file opens a page that says what "
		"happens before anything is deleted: the file goes to the recycle folder of its disk, and only while another "
		"file of its book stays. A file in a Calibre library is never offered for removal."));
	if (figures == NULL || figures->error != NULL) {
		g_autofree gchar *text = g_strdup_printf("The duplicates of books could not be read: %s.", figures != NULL &&
			figures->error != NULL ? figures->error->message : "unknown");

		ADD(part, axis_web_storage_text("notice notice-warning", text));
		return HTMX_NODE(part);
	}
	n = axis_db_result_get_n_rows(figures->rows);
	if (n == 0)
		ADD(part, axis_web_storage_text(NULL, "No two files of books are of one work."));
	for (i = 1; i <= n; i++) {
		if (i < n && g_strcmp0(axis_db_result_get_text(figures->rows, i, 0), axis_db_result_get_text(figures->rows,
		        first, 0)) == 0)
			continue;
		/* (A group cut by the bound of files is still shown with what was
		 * read; its count says how many it has.) */
		ADD(part, group_card(figures->rows, first, i, admin));
		first = i;
	}
	if (n >= FILES_SHOWN)
		ADD(part, axis_web_storage_text("help", "Only the first 3,000 files of duplicates are listed."));
	return HTMX_NODE(part);
}

void
axis_books_duplicates_register(
	AxisBooks *self,
	AxisWeb   *web
){
	AxisWebDuplicatesPart part;

	memset(&part, 0, sizeof(part));
	part.collect = collect;
	part.render = render;
	part.free_figures = figures_free;
	part.user_data = self;
	axis_web_add_duplicates_part(web, &part);
}
