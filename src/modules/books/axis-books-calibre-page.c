/*
 * axis-books-calibre-page.c - the Calibre library page of Books
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * (add-books-module, stage 3, task 5.3.)  /books/calibre, for
 * administrators: each Calibre library with what its last read found, Read
 * now, and its books that Axis did not match (with what each says and why,
 * and Choose the book, /books/calibre/book/<id>/choose); and, for each
 * ingest folder, the Calibre library its application fills.  Every library
 * has the id library-<root id>, which the Storage pages link to; every book
 * that Axis did not match calibre-book-<id>.  Nothing on this page writes in
 * a library: the page says so.
 */

#include "modules/books/axis-books-calibre.h"

#include <string.h>

#include "library/axis-library-name.h"
#include "meta/axis-meta-book.h"
#include "modules/books/axis-books-private.h"
#include "web/axis-web-browser-private.h"
#include "web/axis-web-place.h"
#include "web/axis-web-storage-private.h"
#include "web/axis-web-action-row.h"

#define ADD axis_web_storage_add

/* The books not matched that a library's card lists, at most. */
#define UNMATCHED_SHOWN 200

/* The longest search on Choose the book, in bytes. */
#define MAX_QUERY_BYTES 200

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

static gint64
number_of(const gchar *text)
{
	guint64 value = 0;

	if (text == NULL || text[0] == '\0' || strlen(text) > 18 ||
	    !g_ascii_string_to_unsigned(text, 10, 0, G_MAXINT64, &value, NULL))
		return -1;
	return (gint64)value;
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

static HtmxNode *
span_text(const gchar *text)
{
	HtmxSpan *span = htmx_span_new();

	htmx_node_set_text_content(HTMX_NODE(span), text);
	return HTMX_NODE(span);
}

/* "Ann Example/The Saltmere Ledger (12)", one line of printable text. */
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

static HtmxNode *
guide_line(void)
{
	HtmxP *line = htmx_p_new();
	HtmxA *link = htmx_a_new_with_href(AXIS_WEB_BOOKS_ON_DISK_GUIDE_URL);

	htmx_element_add_class(HTMX_ELEMENT(line), "help");
	ADD(line, span_text("How to add a Calibre library read-only, and what Axis reads in it: the guide "));
	htmx_node_set_text_content(HTMX_NODE(link), AXIS_WEB_BOOKS_ON_DISK_GUIDE_NAME);
	htmx_a_set_target(link, "_blank");
	htmx_a_set_rel(link, "noreferrer noopener");
	ADD(line, link);
	ADD(line, span_text("."));
	return HTMX_NODE(line);
}

/* ── The page ───────────────────────────────────────────────────── */

typedef struct
{
	AxisDbResult *libraries;
	AxisDbResult *unmatched;
	AxisDbResult *ingest;
	GError       *error;
} PageWork;

static void
page_work_free(gpointer data)
{
	PageWork *work = data;

	g_clear_pointer(&work->libraries, axis_db_result_free);
	g_clear_pointer(&work->unmatched, axis_db_result_free);
	g_clear_pointer(&work->ingest, axis_db_result_free);
	g_clear_error(&work->error);
	g_free(work);
}

static void
page_run(
	AxisBooks *self,
	gpointer   data
){
	PageWork *work = data;

	if (!axis_db_pool_exec(self->pool, "SELECT r.id, r.name, r.rel_path, v.name,"
	        " coalesce((extract(epoch FROM l.read_at) * 1000000)::bigint, 0), l.read_text, l.problem,"
	        " coalesce(l.books, 0), coalesce(l.matched, 0), coalesce(l.pending, 0), l.started_at IS NOT NULL,"
	        " coalesce(l.asked_at > coalesce(l.read_at, '-infinity'), false),"
	        " (SELECT count(*) FROM book_calibre_book b WHERE b.root_id = r.id AND b.match_state IN ('unsure', 'none')),"
	        " (SELECT count(*) FROM book_calibre_book b JOIN book k ON k.title_id = b.title_id WHERE b.root_id = r.id"
	        "  AND b.match_state = 'matched')"
	        " FROM library_root r JOIN volume v ON v.id = r.volume_id"
	        " LEFT JOIN book_calibre_library l ON l.root_id = r.id"
	        " WHERE r.media_type = 'books' AND r.mode = 'calibre' ORDER BY r.name, r.id", 0, NULL, &work->libraries,
	        &work->error) ||
	    !axis_db_pool_exec(self->pool, "SELECT b.root_id, b.path, b.said_title, b.said_authors, b.said_isbn,"
	        " b.match_state, b.match_text, b.state, b.problem, b.id FROM book_calibre_book b"
	        " JOIN library_root r ON r.id = b.root_id"
	        " WHERE r.mode = 'calibre' AND b.match_state IN ('unsure', 'none', 'waiting')"
	        " ORDER BY b.root_id, b.match_state, b.path LIMIT " G_STRINGIFY(UNMATCHED_SHOWN), 0, NULL, &work->unmatched,
	        &work->error) ||
	    !axis_db_pool_exec(self->pool, "SELECT r.id, r.name, v.name, coalesce(ic.calibre_root_id, 0)"
	        " FROM library_root r JOIN volume v ON v.id = r.volume_id"
	        " LEFT JOIN book_ingest_calibre ic ON ic.ingest_root_id = r.id"
	        " WHERE r.media_type = 'books' AND r.mode = 'handover' ORDER BY r.name, r.id", 0, NULL, &work->ingest,
	        &work->error))
		return;
	g_atomic_int_set(&self->calibre_libraries, (gint)MIN(axis_db_result_get_n_rows(work->libraries), 1000));
}

static HtmxNode *
library_card(
	HtmxRequest *request,
	PageWork    *work,
	guint        row
){
	AxisDbResult *l = work->libraries;
	gint64 root_id = row_int(l, row, 0);
	g_autofree gchar *card_id = g_strdup_printf("library-%" G_GINT64_FORMAT, root_id);
	g_autofree gchar *where = g_strdup_printf("%s, on the disk %s. Axis only reads it: it never opens metadata.db, "
		"and never writes, moves, renames or deletes anything in it.", axis_db_result_get_text(l, row, 2),
		axis_db_result_get_text(l, row, 3));
	g_autofree gchar *action = g_strdup_printf(AXIS_BOOKS_CALIBRE_PATH "/%" G_GINT64_FORMAT "/read", root_id);
	g_autofree gchar *when = axis_web_storage_format_time(row_int(l, row, 4), "not yet");
	g_autofree gchar *status = NULL;
	g_autofree gchar *counts = NULL;
	HtmxNode *card = axis_web_storage_card(axis_db_result_get_text(l, row, 1));
	HtmxForm *form;
	gboolean any = FALSE;
	guint i;

	htmx_element_set_id(HTMX_ELEMENT(card), card_id);
	ADD(card, axis_web_storage_text("help", where));
	status = g_strdup_printf("Last read: %s%s%s%s", when, axis_db_result_get_text(l, row, 5) != NULL ? ". " : "",
		axis_db_result_get_text(l, row, 5) != NULL ? axis_db_result_get_text(l, row, 5) : "",
		axis_db_result_get_text(l, row, 5) != NULL ? "" : ".");
	ADD(card, axis_web_storage_text(NULL, status));
	if (axis_db_result_get_boolean(l, row, 10, &any) && any)
		ADD(card, axis_web_storage_text("help", "A read is going on: Axis reads a large library a minute at a time, "
			"and goes on within ten minutes."));
	else if (axis_db_result_get_boolean(l, row, 11, &any) && any)
		ADD(card, axis_web_storage_text("help", "A read was asked for: it begins within a minute."));
	if (axis_db_result_get_text(l, row, 6) != NULL)
		ADD(card, axis_web_storage_text("notice notice-warning", axis_db_result_get_text(l, row, 6)));
	counts = g_strdup_printf("%" G_GINT64_FORMAT " book %s; %" G_GINT64_FORMAT " matched to a book (%" G_GINT64_FORMAT
		" of them books Axis manages, which are In library); %" G_GINT64_FORMAT " not matched; %" G_GINT64_FORMAT
		" still to match.", row_int(l, row, 7), row_int(l, row, 7) == 1 ? "folder" : "folders", row_int(l, row, 8),
		row_int(l, row, 13), row_int(l, row, 12), row_int(l, row, 9));
	ADD(card, axis_web_storage_text("help", counts));
	form = post_form(request, action);
	ADD(form, submit_button("Read now", "button-primary"));
	ADD(card, HTMX_NODE(form));
	ADD(card, axis_web_storage_text("help", "Read now reads the library's folders and metadata.opf files again; it "
		"changes nothing in the library."));

	/* What it could not match: a person sees what each says, and why. */
	{
		static const AxisWebColumn columns[] = {
			{ "Book folder", AXIS_WEB_COL_NAME },
			{ "What it says", AXIS_WEB_COL_WIDE },
			{ "Why not matched", AXIS_WEB_COL_WIDE },
			{ "Actions", AXIS_WEB_COL_LINKS },
			{ NULL, 0 }
		};
		HtmxNode *table = NULL;
		HtmxTbody *body = NULL;

		for (i = 0; i < axis_db_result_get_n_rows(work->unmatched); i++) {
			g_autofree gchar *path = NULL;
			g_autofree gchar *said = NULL;
			g_autofree gchar *row_id = NULL;
			g_autofree gchar *choose = NULL;
			const gchar *why;
			HtmxTd *actions;
			HtmxTr *tr;

			if (row_int(work->unmatched, i, 0) != root_id)
				continue;
			if (table == NULL) {
				table = axis_web_table_new("calibre-unmatched", columns);
				body = htmx_tbody_new();
			}
			path = shown_path(axis_db_result_get_text(work->unmatched, i, 1));
			said = axis_db_result_get_text(work->unmatched, i, 2) != NULL || axis_db_result_get_text(work->unmatched,
				i, 3) != NULL ? axis_books_said_label(axis_db_result_get_text(work->unmatched, i, 2),
				axis_db_result_get_text(work->unmatched, i, 3)) : g_strdup("Nothing of its title or authors");
			if (axis_db_result_get_text(work->unmatched, i, 4) != NULL) {
				g_autofree gchar *with = g_strdup_printf("%s, ISBN %s", said, axis_db_result_get_text(work->unmatched,
					i, 4));

				g_free(said);
				said = g_steal_pointer(&with);
			}
			why = axis_db_result_get_text(work->unmatched, i, 8) != NULL ? axis_db_result_get_text(work->unmatched, i,
				8) : axis_db_result_get_text(work->unmatched, i, 6);
			row_id = g_strdup_printf("calibre-book-%" G_GINT64_FORMAT, row_int(work->unmatched, i, 9));
			choose = g_strdup_printf(AXIS_BOOKS_CALIBRE_PATH "/book/%" G_GINT64_FORMAT "/choose",
				row_int(work->unmatched, i, 9));
			tr = htmx_tr_new();
			htmx_element_set_id(HTMX_ELEMENT(tr), row_id);
			ADD(tr, htmx_td_new_with_text(path));
			ADD(tr, htmx_td_new_with_text(said));
			ADD(tr, htmx_td_new_with_text(why != NULL ? why : ""));
			actions = htmx_td_new();
			ADD(actions, axis_web_action_link_new(AXIS_WEB_ACTION_PLAIN, choose, "Choose the book"));
			ADD(tr, actions);
			ADD(body, tr);
		}
		if (table != NULL) {
			ADD(card, axis_web_storage_text(NULL, "Not matched: Axis does not guess. A managed book whose Calibre book "
				"is one of these is not In library, so Axis searches for it and hands it over again. Choose the book "
				"tells Axis which book it is: Axis then does neither, and writes nothing in the library."));
			ADD(table, body);
			ADD(card, table);
		}
	}
	return card;
}

static HtmxNode *
ingest_card(
	HtmxRequest *request,
	PageWork    *work
){
	HtmxNode *card = axis_web_storage_card("The Calibre library of each ingest folder");
	guint n = axis_db_result_get_n_rows(work->ingest);
	guint i;

	htmx_element_set_id(HTMX_ELEMENT(card), "ingest");
	ADD(card, axis_web_storage_text("help", "When a library application such as Calibre-Web-Automated takes the "
		"books of an ingest folder into a Calibre library that Axis reads, name that library here: Axis then confirms "
		"each hand-over once the book is in the library, and does not hand over a book that is there already."));
	if (n == 0)
		ADD(card, axis_web_storage_text("no-results", "There is no ingest folder."));
	for (i = 0; i < n; i++) {
		gint64 ingest_id = row_int(work->ingest, i, 0);
		gint64 chosen = row_int(work->ingest, i, 3);
		g_autofree gchar *action = g_strdup_printf(AXIS_BOOKS_CALIBRE_PATH "/ingest/%" G_GINT64_FORMAT, ingest_id);
		g_autofree gchar *select_id = g_strdup_printf("ingest-%" G_GINT64_FORMAT, ingest_id);
		g_autofree gchar *label_text = g_strdup_printf("%s, on %s", axis_db_result_get_text(work->ingest, i, 1),
			axis_db_result_get_text(work->ingest, i, 2));
		HtmxForm *form = post_form(request, action);
		HtmxDiv *field = htmx_div_new();
		HtmxLabel *label = htmx_label_new_for(select_id);
		HtmxSelect *select = htmx_select_new_with_name("calibre");
		HtmxOption *none = htmx_option_new_with_value("0", "None");
		guint k;

		htmx_element_add_class(HTMX_ELEMENT(field), "field");
		htmx_node_set_text_content(HTMX_NODE(label), label_text);
		htmx_element_set_id(HTMX_ELEMENT(select), select_id);
		htmx_option_set_selected(none, chosen <= 0);
		ADD(select, none);
		for (k = 0; k < axis_db_result_get_n_rows(work->libraries); k++) {
			g_autofree gchar *value = g_strdup_printf("%" G_GINT64_FORMAT, row_int(work->libraries, k, 0));
			HtmxOption *option = htmx_option_new_with_value(value, axis_db_result_get_text(work->libraries, k, 1));

			htmx_option_set_selected(option, row_int(work->libraries, k, 0) == chosen);
			ADD(select, option);
		}
		ADD(field, label);
		ADD(field, select);
		ADD(form, field);
		ADD(form, submit_button("Save", NULL));
		ADD(card, HTMX_NODE(form));
	}
	return card;
}

static HtmxResponse *
page_done(
	AxisBooks   *self,
	HtmxRequest *request,
	gpointer     data
){
	PageWork *work = data;
	g_autoptr(HtmxDiv) content = htmx_div_new();
	const gchar *done = htmx_request_get_query_param(request, "done");
	HtmxHeading *h1 = htmx_h1_new();
	guint n;
	guint i;

	(void)self;
	if (work->error != NULL)
		return axis_web_internal_error(request, work->error);
	n = axis_db_result_get_n_rows(work->libraries);
	htmx_node_set_text_content(HTMX_NODE(h1), "Calibre library");
	ADD(content, h1);
	ADD(content, axis_web_page_intro("The books already in a Calibre library that Calibre or Calibre-Web-Automated "
		"keeps. Axis reads each book folder's metadata.opf, once a day and when you ask, and a managed book found "
		"there is In library: Axis does not search for it or hand it over. Axis never writes in the library."));
	if (g_strcmp0(done, "asked") == 0)
		ADD(content, axis_web_storage_text("notice notice-ok", "The read is queued: it begins within a minute, and "
			"changes nothing in the library."));
	else if (g_strcmp0(done, "saved") == 0)
		ADD(content, axis_web_storage_text("notice notice-ok", "Saved."));
	else if (g_strcmp0(done, "chosen") == 0)
		ADD(content, axis_web_storage_text("notice notice-ok", "Chosen: a managed book of it is In library there, so "
			"Axis does not search for it or hand it over. Nothing was written in the library."));
	ADD(content, guide_line());
	if (n == 0) {
		HtmxP *line = htmx_p_new();

		ADD(line, span_text("There is no Calibre library yet. Open "));
		ADD(line, axis_web_browser_link("/storage", "Storage"));
		ADD(line, span_text(", open a disk, and add a library folder for Books of the kind \"A Calibre library that "
			"Axis only reads\". Movies and TV have no such kind."));
		ADD(content, line);
	}
	for (i = 0; i < n; i++)
		ADD(content, library_card(request, work, i));
	ADD(content, ingest_card(request, work));
	return axis_web_page_respond(request, "Calibre library", HTMX_NODE(content));
}

static HtmxResponse *
handle_page(HtmxRequest *request, GHashTable *params, gpointer user_data)
{
	(void)params;
	return axis_books_web_dispatch(user_data, request, page_run, page_done, g_new0(PageWork, 1), page_work_free);
}

/* ── A person's word ────────────────────────────────────────────── */

typedef struct
{
	gboolean  ingest;
	gint64    id;
	gint64    calibre_id;
	gchar    *user;
	GError   *error;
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

	if (work->ingest)
		(void)axis_books_calibre_set_ingest(self, work->id, work->calibre_id, work->user, &work->error);
	else
		(void)axis_books_calibre_ask(self, work->id, work->user, &work->error);
}

static HtmxResponse *
word_done(
	AxisBooks   *self,
	HtmxRequest *request,
	gpointer     data
){
	WordWork *work = data;
	g_autofree gchar *place = NULL;

	(void)self;
	if (work->error != NULL) {
		g_autofree gchar *message = NULL;

		if (work->error->domain != AXIS_BOOKS_ERROR)
			return axis_web_internal_error(request, work->error);
		message = g_strdup_printf("%c%s%s", g_ascii_toupper(work->error->message[0]), work->error->message + 1,
			g_str_has_suffix(work->error->message, ".") ? "" : ".");
		return axis_web_error_respond_link(request, work->error->code == AXIS_BOOKS_ERROR_NOT_FOUND ? 404 : 400,
			work->ingest ? "Not saved" : "Not queued", message, AXIS_BOOKS_CALIBRE_PATH, "Open the Calibre library page");
	}
	if (work->ingest) {
		axis_web_storage_audit(request, "ingest folder %" G_GINT64_FORMAT " Calibre library set to %" G_GINT64_FORMAT,
			work->id, work->calibre_id);
		return axis_web_place_redirect(request, AXIS_BOOKS_CALIBRE_PATH, "saved", "ingest");
	}
	axis_web_storage_audit(request, "Calibre library %" G_GINT64_FORMAT " read asked for", work->id);
	place = g_strdup_printf("library-%" G_GINT64_FORMAT, work->id);
	return axis_web_place_redirect(request, AXIS_BOOKS_CALIBRE_PATH, "asked", place);
}

static HtmxResponse *
start_word(
	HtmxRequest *request,
	GHashTable  *params,
	gpointer     user_data,
	gboolean     ingest
){
	WordWork *work = g_new0(WordWork, 1);

	work->ingest = ingest;
	work->user = g_strdup(axis_web_request_get_username(request));
	work->id = number_of(params != NULL ? g_hash_table_lookup(params, "id") : NULL);
	if (work->id <= 0) {
		word_work_free(work);
		return axis_web_error_respond(request, 404, "Not found", "There is no such library folder.");
	}
	if (ingest) {
		work->calibre_id = number_of(htmx_request_get_form_value(request, "calibre"));
		if (work->calibre_id < 0) {
			word_work_free(work);
			return axis_web_error_respond(request, 400, "Not saved", "Choose a Calibre library, or None.");
		}
	}
	return axis_books_web_dispatch(user_data, request, word_run, word_done, work, word_work_free);
}

static HtmxResponse *
handle_read(HtmxRequest *request, GHashTable *params, gpointer user_data)
{
	return start_word(request, params, user_data, FALSE);
}

static HtmxResponse *
handle_ingest(HtmxRequest *request, GHashTable *params, gpointer user_data)
{
	return start_word(request, params, user_data, TRUE);
}

/* ── Choose the book: a search as Add a book's ──────────────────── */

typedef struct
{
	gint64                      id;
	gint64                      title_id;
	gchar                      *query;
	gchar                      *isbn;
	gchar                      *user;
	gboolean                    too_long;
	AxisDbResult               *row;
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
	g_free(work->user);
	g_clear_pointer(&work->row, axis_db_result_free);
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
	if (!axis_db_pool_exec(self->pool, "SELECT b.path, r.name, b.said_title, b.said_authors, b.said_isbn, b.match_text"
	        " FROM book_calibre_book b JOIN library_root r ON r.id = b.root_id WHERE b.id = $1::bigint"
	        " AND r.mode = 'calibre' AND b.match_state IN ('none', 'unsure', 'waiting')", 1, params, &work->row,
	        &work->error))
		return;
	if (axis_db_result_get_n_rows(work->row) == 0)
		return;
	/* With no search yet: what the book folder says. */
	if (work->query == NULL && !work->too_long) {
		const gchar *title = axis_db_result_get_text(work->row, 0, 2);
		const gchar *authors = axis_db_result_get_text(work->row, 0, 3);
		g_autofree gchar *raw = NULL;

		if (axis_db_result_get_text(work->row, 0, 4) != NULL)
			raw = g_strdup(axis_db_result_get_text(work->row, 0, 4));
		else if (title != NULL)
			raw = g_strdup_printf("%s%s%s", title, authors != NULL ? " " : "", authors != NULL ? authors : "");
		if (raw != NULL && strlen(raw) <= MAX_QUERY_BYTES)
			work->query = axis_meta_query_clean(raw);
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
	g_autofree gchar *action = g_strdup_printf(AXIS_BOOKS_CALIBRE_PATH "/book/%" G_GINT64_FORMAT "/choose", work->id);
	g_autofree gchar *shown = NULL;
	g_autofree gchar *intro = NULL;
	HtmxHeading *h1 = htmx_h1_new();
	HtmxForm *search = htmx_form_new();
	HtmxInput *box = htmx_input_new(HTMX_INPUT_SEARCH);
	HtmxLabel *label = htmx_label_new_for("calibre-q");
	guint n = work->answer.titles != NULL ? work->answer.titles->len : 0;
	guint i;

	(void)self;
	if (work->error != NULL)
		return axis_web_internal_error(request, work->error);
	if (work->row == NULL || axis_db_result_get_n_rows(work->row) == 0)
		return axis_web_error_respond_link(request, 404, "Not found", "That book folder is not one that Axis did not "
			"match.", AXIS_BOOKS_CALIBRE_PATH, "Open the Calibre library page");
	shown = shown_path(axis_db_result_get_text(work->row, 0, 0));
	htmx_node_set_text_content(HTMX_NODE(h1), "Choose the book");
	ADD(content, h1);
	intro = g_strdup_printf("Find the book that %s, in the Calibre library %s, is. Axis then knows it: a managed "
		"book of it is In library there, so Axis does not search for it or hand it over. Axis writes nothing in the "
		"library.", shown, axis_db_result_get_text(work->row, 0, 1));
	ADD(content, axis_web_page_intro(intro));
	if (axis_db_result_get_text(work->row, 0, 5) != NULL) {
		g_autofree gchar *why = g_strdup_printf("Why Axis did not match it: %s", axis_db_result_get_text(work->row, 0,
			5));

		ADD(content, axis_web_storage_text("help", why));
	}
	htmx_element_set_attribute(HTMX_ELEMENT(search), "method", "get");
	htmx_element_set_attribute(HTMX_ELEMENT(search), "action", action);
	htmx_element_set_attribute(HTMX_ELEMENT(search), "role", "search");
	htmx_element_add_class(HTMX_ELEMENT(search), "inline-form");
	{
		HtmxDiv *field = htmx_div_new();

		htmx_element_add_class(HTMX_ELEMENT(field), "field");
		htmx_node_set_text_content(HTMX_NODE(label), "Title, author or ISBN");
		ADD(field, label);
		htmx_element_set_id(HTMX_ELEMENT(box), "calibre-q");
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
			ADD(form, span_text(text->str));
			htmx_input_set_name(hidden, "title");
			htmx_input_set_value(hidden, value);
			ADD(form, hidden);
			ADD(form, submit_button("This is the book", "button-small"));
			ADD(li, form);
			ADD(ul, li);
		}
		ADD(content, ul);
	}
	{
		HtmxP *back = htmx_p_new();

		ADD(back, axis_web_browser_link(AXIS_BOOKS_CALIBRE_PATH, "Back to the Calibre library page"));
		ADD(content, back);
	}
	return axis_web_page_respond(request, "Choose the book", HTMX_NODE(content));
}

static HtmxResponse *
handle_choose_page(HtmxRequest *request, GHashTable *params, gpointer user_data)
{
	ChooseWork *work = g_new0(ChooseWork, 1);
	const gchar *raw = htmx_request_get_query_param(request, "q");

	work->id = number_of(params != NULL ? g_hash_table_lookup(params, "id") : NULL);
	if (work->id <= 0) {
		choose_work_free(work);
		return axis_web_error_respond(request, 404, "Not found", "There is no such book folder.");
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

static void
chosen_run(
	AxisBooks *self,
	gpointer   data
){
	ChooseWork *work = data;

	(void)axis_books_calibre_choose(self, work->id, work->title_id, work->user, &work->error);
}

static HtmxResponse *
chosen_done(
	AxisBooks   *self,
	HtmxRequest *request,
	gpointer     data
){
	ChooseWork *work = data;

	(void)self;
	if (work->error != NULL) {
		g_autofree gchar *message = NULL;

		if (work->error->domain != AXIS_BOOKS_ERROR)
			return axis_web_internal_error(request, work->error);
		message = g_strdup_printf("%c%s%s", g_ascii_toupper(work->error->message[0]), work->error->message + 1,
			g_str_has_suffix(work->error->message, ".") ? "" : ".");
		return axis_web_error_respond_link(request, work->error->code == AXIS_BOOKS_ERROR_NOT_FOUND ? 404 : 400,
			"Not chosen", message, AXIS_BOOKS_CALIBRE_PATH, "Open the Calibre library page");
	}
	axis_web_storage_audit(request, "Calibre book folder %" G_GINT64_FORMAT " chosen as title %" G_GINT64_FORMAT,
		work->id, work->title_id);
	return axis_web_place_redirect(request, AXIS_BOOKS_CALIBRE_PATH, "chosen", NULL);
}

static HtmxResponse *
handle_choose(HtmxRequest *request, GHashTable *params, gpointer user_data)
{
	ChooseWork *work = g_new0(ChooseWork, 1);

	work->user = g_strdup(axis_web_request_get_username(request));
	work->id = number_of(params != NULL ? g_hash_table_lookup(params, "id") : NULL);
	if (work->id <= 0) {
		choose_work_free(work);
		return axis_web_error_respond(request, 404, "Not found", "There is no such book folder.");
	}
	work->title_id = number_of(htmx_request_get_form_value(request, "title"));
	if (work->title_id <= 0) {
		choose_work_free(work);
		return axis_web_error_respond(request, 400, "Not chosen", "Choose one of the books that the search found.");
	}
	return axis_books_web_dispatch(user_data, request, chosen_run, chosen_done, work, choose_work_free);
}

void
axis_books_calibre_register(
	AxisBooks *self,
	AxisWeb   *web
){
	axis_web_route_full(web, HTMX_METHOD_GET, AXIS_BOOKS_CALIBRE_PATH, AXIS_WEB_ROUTE_ADMIN, handle_page, self);
	axis_web_route_full(web, HTMX_METHOD_POST, AXIS_BOOKS_CALIBRE_PATH "/:id/read", AXIS_WEB_ROUTE_ADMIN, handle_read,
		self);
	axis_web_route_full(web, HTMX_METHOD_POST, AXIS_BOOKS_CALIBRE_PATH "/ingest/:id", AXIS_WEB_ROUTE_ADMIN,
		handle_ingest, self);
	axis_web_route_full(web, HTMX_METHOD_GET, AXIS_BOOKS_CALIBRE_PATH "/book/:id/choose", AXIS_WEB_ROUTE_ADMIN,
		handle_choose_page, self);
	axis_web_route_full(web, HTMX_METHOD_POST, AXIS_BOOKS_CALIBRE_PATH "/book/:id/choose", AXIS_WEB_ROUTE_ADMIN,
		handle_choose, self);
}
