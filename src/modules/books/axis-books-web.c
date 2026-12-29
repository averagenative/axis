/*
 * axis-books-web.c - the Books module's pages, its part of the dashboard and
 * its piece of a book's cards and title page
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 *   GET  /books                 every book Axis manages, with its state
 *   GET  /books/wanted          the books that are wanted, each with why
 *   GET  /books/history         what Axis did for books
 *   GET  /books/add?q=          find a book by title, author or ISBN, and
 *                               add it (administrators)
 *   GET  /books/:id             a book: its cover, people, state and why,
 *                               editions, settings and history
 *   GET  /books/profiles        the format profiles (administrators)
 *   GET  /books/details         Book details: which provider gives the
 *                               details, Hardcover's sign-in, Open
 *                               Library's contact (administrators; System,
 *                               Sources)
 *   POST /books                 add a book (title=, profile=, root=,
 *                               monitored=yes)
 *   POST /books/:id/edit        its profile, folder and monitoring
 *   POST /books/:id/remove      stop managing it (confirm=yes)
 *
 * Anyone logged in sees the books and their states; every action is an
 * administrator's (AXIS_WEB_ROUTE_ADMIN and the shell's CSRF check), and is
 * recorded in the book's history with the user.  While the module is off
 * the shell answers 404 for all of these.  No page has a script of its own:
 * the forms are plain forms.
 */

#include "modules/books/axis-books-private.h"
#include "core/axis-region.h"
#include "modules/books/axis-books-convert.h"
#include "modules/books/axis-books-calibre.h"
#include "modules/books/axis-books-follows.h"
#include "modules/books/axis-books-import-folder.h"
#include "modules/books/axis-books-irc.h"
#include "modules/books/axis-books-mail.h"
#include "modules/books/axis-books-read.h"
#include "modules/books/axis-books-source.h"

#include <string.h>

#include "acquire/axis-acquire-ready.h"
#include "library/axis-library-name.h"
#include "quality/axis-quality.h"
#include "web/axis-web-action-row.h"
#include "web/axis-web-back.h"
#include "web/axis-web-description.h"
#include "web/axis-web-manual.h"
#include "web/axis-web-auth-private.h"
#include "web/axis-web-browser-private.h"
#include "web/axis-web-private.h"
#include "web/axis-web-meta-private.h"
#include "web/axis-web-place.h"
#include "web/axis-web-storage-private.h"
#include "web/axis-web-table.h"
#include "web/axis-web-text.h"
#include "web/axis-web-titles.h"
#include "meta/axis-meta-json.h"
#include "meta/axis-meta-openlibrary-parse.h"

#define ADD axis_web_storage_add

/* Events on a page of the history, and on a book's page. */
#define HISTORY_PAGE      50
#define BOOK_HISTORY      20

/* Books on a page of a list. */
#define LIST_PAGE         60

/* The longest search taken. */
#define MAX_QUERY_BYTES   200

/* ── Work off the main loop ─────────────────────────────────────── */

typedef struct
{
	AxisBooks          *owner;
	AxisBooksWorkFunc   work;
	AxisBooksDoneFunc   done;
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
	axis_books_unref(task->owner);
	g_free(task);
}

HtmxResponse *
axis_books_web_dispatch(
	AxisBooks          *self,
	HtmxRequest        *request,
	AxisBooksWorkFunc   work,
	AxisBooksDoneFunc   done,
	gpointer            data,
	GDestroyNotify      free_data
){
	HtmxResponse *returned;
	GTask *gtask;
	Task *task;

	if (self->stopping || self->pending >= AXIS_BOOKS_MAX_PENDING) {
		if (free_data != NULL)
			free_data(data);
		returned = axis_web_error_respond(request, 503, "Busy", "The server is busy. Try again in a few seconds.");
		htmx_response_add_header(returned, "Retry-After", "5");
		return returned;
	}
	task = g_new0(Task, 1);
	task->owner = axis_books_ref(self);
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
state_badge(AxisBookState state)
{
	const gchar *css = NULL;

	switch (state) {
	case AXIS_BOOK_WANTED:
		css = "badge-warn";
		break;
	case AXIS_BOOK_NOT_OUT_YET:
	case AXIS_BOOK_TO_IMPORT:
		css = "badge-note";
		break;
	case AXIS_BOOK_SEARCHING:
	case AXIS_BOOK_DOWNLOADING:
		css = "badge-running";
		break;
	case AXIS_BOOK_IN_LIBRARY:
	case AXIS_BOOK_HANDED_OVER:
		css = "badge-succeeded";
		break;
	case AXIS_BOOK_ATTENTION:
		css = "badge-failed";
		break;
	default:
		break;
	}
	return axis_web_browser_badge(axis_book_state_label(state), css);
}

static gchar *
book_href(gint64 id)
{
	return g_strdup_printf("/books/%" G_GINT64_FORMAT, id);
}

/* The state of a book that Axis manages, for the corner of a cover: a mark as a
 * movie's, solid over the picture, and the way to the book's page. */
static HtmxNode *
state_mark_link(const AxisBookFacts *book)
{
	AxisBookState state = axis_book_derive(book, NULL);
	g_autofree gchar *href = book_href(book->id);
	g_autofree gchar *css = g_strdup_printf("film-mark-%s", axis_book_state_name(state));
	g_autofree gchar *words = g_strdup_printf("%s in Books, %s: open it", book->title, axis_book_state_label(state));
	HtmxA *mark = htmx_a_new_with_href(href);

	htmx_element_add_class(HTMX_ELEMENT(mark), "film-mark");
	htmx_element_add_class(HTMX_ELEMENT(mark), css);
	htmx_element_set_attribute(HTMX_ELEMENT(mark), "aria-label", words);
	htmx_node_set_text_content(HTMX_NODE(mark), axis_book_state_label(state));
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

static gint64
param_id(GHashTable *params)
{
	return number_of(params != NULL ? g_hash_table_lookup(params, "id") : NULL);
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
		const AxisBookProfile *profile = g_ptr_array_index(profiles, i);
		g_autofree gchar *value = g_strdup_printf("%" G_GINT64_FORMAT, profile->id);
		HtmxOption *option = htmx_option_new_with_value(value, profile->name);

		if (profile->id == chosen || (chosen == 0 && i == 0))
			htmx_option_set_selected(option, TRUE);
		ADD(select, option);
	}
	ADD(field, select);
	return HTMX_NODE(field);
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

/* The guide to handing books to a library application (docs/), in the
 * project's public repository. */

/* "... see the guide Hand books to Calibre-Web-Automated." with the guide a
 * link that opens in a tab of its own. */
static HtmxNode *
guide_line(const gchar *before)
{
	HtmxP *line = htmx_p_new();
	HtmxA *link = htmx_a_new_with_href(AXIS_WEB_HANDOVER_GUIDE_URL);

	htmx_element_add_class(HTMX_ELEMENT(line), "help");
	ADD(line, text_node(HTMX_NODE(htmx_span_new()), NULL, before));
	htmx_node_set_text_content(HTMX_NODE(link), AXIS_WEB_HANDOVER_GUIDE_NAME);
	htmx_a_set_target(link, "_blank");
	htmx_a_set_rel(link, "noreferrer noopener");
	ADD(line, link);
	ADD(line, text_node(HTMX_NODE(htmx_span_new()), NULL, "."));
	return HTMX_NODE(line);
}

/* What to do when no library folder for Books exists, with Storage a link
 * to the address of the dashboard's checklist item "Add a library folder
 * for Books".  Only an administrator's forms have it: nobody else can add a
 * folder. */
static HtmxNode *
no_folder_help(void)
{
	HtmxNode *line = HTMX_NODE(htmx_p_new());

	htmx_element_add_class(HTMX_ELEMENT(line), "help");
	return words_with_link(line, "There is no library folder for Books yet. A book can wait without one. Before "
		"Axis searches for books, open ", axis_ready_item_href(AXIS_READY_BOOKS_ROOT), "Storage", ", open a disk, and add a "
		"library folder whose \"What it holds\" is Books.");
}

/* A select of the library folders for Books, with "None yet"; @chosen
 * marked (-1: the only folder when there is one, else none).  Only an
 * administrator's forms have it. */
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
		const AxisBooksFolder *folder = g_ptr_array_index(folders, i);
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

/* The notice a page shows after an action came back to it. */
static HtmxNode *
done_notice(HtmxRequest *request)
{
	const gchar *done = htmx_request_get_query_param(request, "done");
	const gchar *text = NULL;

	if (g_strcmp0(done, "added") == 0)
		text = "Added to Books. Its state below says where it stands.";
	else if (g_strcmp0(done, "saved") == 0)
		text = "Saved.";
	else if (g_strcmp0(done, "removed") == 0)
		text = "Removed: Axis does not manage that book any more. Its history keeps its name.";
	else if (g_strcmp0(done, "search-queued") == 0)
		text = "A search for it is queued: its state and Releases below show what it finds.";
	else if (g_strcmp0(done, "search-in-hand") == 0)
		text = "Nothing new was asked for: a search for it was queued or running already.";
	else if (g_strcmp0(done, "search-recent") == 0)
		text = "Nothing new was asked for: a search for it ended a moment ago, and what it found is under Releases.";
	else if (g_strcmp0(done, "unblocked") == 0)
		text = "Taken off the blocklist: a search may take that release again.";
	else if (g_strcmp0(done, "taken-back") == 0)
		text = "Taken back: the file is in the recycle folder of its disk, and the book is wanted again.";
	else if (g_strcmp0(done, "convert-queued") == 0)
		text = "Axis is making an EPUB copy of this book. Read below says where it stands.";
	else if (g_strcmp0(done, "send-queued") == 0)
		text = "Queued: Axis mails it to the device in a moment. Send to Kindle below follows it.";
	else if (g_strcmp0(done, "send-queued-several") == 0)
		text = "Queued: Axis mails it to each device you ticked in a moment. Send to Kindle below follows each send.";
	else if (g_strcmp0(done, "send-open") == 0)
		text = "Nothing new was sent: a send of this book to that device is already on its way.";
	else if (g_strcmp0(done, "send-open-several") == 0)
		text = "Nothing new was sent: a send of this book to each of those devices is already on its way.";
	else if (g_strcmp0(done, "wish-on") == 0)
		text = "Axis sends the book to the device once it is filed.";
	else if (g_strcmp0(done, "wish-off") == 0)
		text = "Axis will not send the book to that device when it arrives.";
	else if (g_strcmp0(done, "taken-already") == 0)
		text = "The file was no longer in the ingest folder: the library application took it, and the book is Handed "
			"over.";
	return text != NULL ? axis_web_storage_text("notice notice-ok", text) : NULL;
}

/* "Book details and covers from Open Library.", linking to it. */
static HtmxNode *
attribution(
	AxisMeta    *meta,
	const gchar *provider
){
	const AxisMetaProviderInfo *info = provider != NULL ? axis_meta_provider_find(meta, provider) : NULL;

	return info != NULL ? axis_web_meta_attribution(info) : NULL;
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
	AxisWebListFilter *filter;	/* NULL for the Wanted page, which has the name alone */
	AxisBooksListPage page;	/* those of this page */
	GPtrArray  *posters;		/* gchar * (nullable), one per fact */
	const AxisMetaProviderInfo *provider;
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
	axis_books_list_page_clear(&work->page);
	g_clear_pointer(&work->posters, g_ptr_array_unref);
	g_clear_error(&work->error);
	g_free(work);
}

static void
list_run(
	AxisBooks *self,
	gpointer   data
){
	ListWork *work = data;
	AxisBookState state = AXIS_BOOK_WANTED;
	guint states = 0;
	guint i;

	/* Wanted: every book Axis looks for, whether a search of it is under
	 * way or it needs attention. */
	if (work->wanted)
		states = 1u << AXIS_BOOK_WANTED | 1u << AXIS_BOOK_SEARCHING | 1u << AXIS_BOOK_ATTENTION;
	else if (work->state != NULL && axis_book_state_from_name(work->state, &state))
		states = 1u << state;
	axis_web_view_choose(self->pool, work->user_id, work->wanted ? "books-wanted" : "books", work->view_asked,
		&work->view);
	if (!work->wanted)
		work->sort = axis_web_sort_choose(self->pool, work->user_id, "books", work->sort_asked, axis_web_sorts_books);
	if (work->filter != NULL && !axis_meta_list_read_choices(self->pool, "SELECT title_id FROM book",
	        &work->filter->choices, &work->error))
		return;
	if (!axis_books_list_page(self, work->name, work->filter != NULL ? &work->filter->values : NULL, states, work->sort != NULL ? work->sort->sort : AXIS_META_LIST_TITLE,
	        work->offset, LIST_PAGE, &work->page, &work->error))
		return;
	work->posters = g_ptr_array_new_with_free_func(g_free);
	for (i = 0; i < work->page.facts->len; i++) {
		const AxisBookFacts *facts = g_ptr_array_index(work->page.facts, i);

		/* The larger size: for Open Library the small one is its "S" image, a
		 * few dozen pixels wide, which a poster shows blurred.  The copy is
		 * fetched once, by the same server-side fetch, and kept. */
		g_ptr_array_add(work->posters, axis_meta_artwork_find(self->meta, facts->poster_provider, facts->poster_ref,
			AXIS_META_ART_POSTER, TRUE));
	}
	work->provider = axis_books_provider(self);
}

static HtmxResponse *
list_done(
	AxisBooks   *self,
	HtmxRequest *request,
	gpointer     data
){
	ListWork *work = data;
	g_autoptr(HtmxDiv) content = htmx_div_new();
	gboolean admin = axis_web_request_is_admin(request);
	g_autofree gchar *next = NULL;
	g_autofree gchar *previous = NULL;
	AxisWebTitleRow *rows;
	AxisWebListAddress address;
	guint total = 0;
	guint i;

	if (work->error != NULL)
		return axis_web_internal_error(request, work->error);
	for (i = 0; i < AXIS_BOOK_N_STATES; i++)
		total += work->page.counts[i];
	ADD(content, heading(1, work->wanted ? "Wanted books" : "Books"));
	ADD(content, axis_web_page_intro(work->wanted ? "The books Axis looks for, each with why. Axis searches the "
		"indexers for a few of them every 15 minutes, those never searched first; Search now on a book's page asks "
		"at once." : "The ebooks Axis looks after for you, each with its state. Axis searches for the wanted ones, "
		"downloads them, checks each file from inside and files it in the book's library folder, shown as In "
		"library."));
	{
		HtmxNode *notice = done_notice(request);

		if (notice != NULL)
			ADD(content, notice);
	}
	if (admin) {
		HtmxP *line = htmx_p_new();

		ADD(line, axis_web_browser_link("/books/add", "Add a book"));
		ADD(content, line);
	}

	memset(&address, 0, sizeof(address));
	address.path = work->wanted ? "/books/wanted" : "/books";
	address.state = work->wanted ? NULL : work->state;
	address.name = work->name;
	address.filter = work->filter;
	address.sort = work->sort != NULL ? work->sort->name : NULL;
	address.view = work->view;
	/* Numbered pages, unless an older address named an offset that is not
	 * the start of a page. */
	address.per_page = LIST_PAGE;
	if (work->offset % LIST_PAGE == 0)
		address.page = work->offset / LIST_PAGE + 1;
	if (!work->wanted) {
		HtmxNav *nav = htmx_nav_new();
		HtmxUl *tabs = htmx_ul_new();

		/* The class and the markup of the Movies and TV lists. */
		htmx_element_add_class(HTMX_ELEMENT(nav), "kind-tabs");
		htmx_element_set_attribute(HTMX_ELEMENT(nav), "aria-label", "Books by state");
		ADD(tabs, axis_web_list_tab_new(&address, NULL, "All", total));
		for (i = 0; i < AXIS_BOOK_N_STATES; i++) {
			/* As on the lists of Movies and TV: a state with no book is not
			 * a tab, unless it is the one shown. */
			if (work->page.counts[i] == 0 && g_strcmp0(work->state, axis_book_state_name(i)) != 0)
				continue;
			ADD(tabs, axis_web_list_tab_new(&address, axis_book_state_name(i), axis_book_state_label(i),
				work->page.counts[i]));
		}
		ADD(nav, tabs);
		ADD(content, nav);
	}
	ADD(content, axis_web_list_bar_new(&address, "books", work->wanted ? NULL : axis_web_sorts_books,
		work->page.facts->len > 0));
	if (!work->wanted) {
		HtmxNode *letters = axis_web_list_letters_new(&address, &work->page.letters);

		if (letters != NULL)
			ADD(content, letters);
	}

	if (work->page.facts->len == 0 && axis_web_list_is_filtered(&address)) {
		ADD(content, axis_web_list_nothing_new(&address, "books"));
	} else if (work->page.facts->len == 0) {
		ADD(content, axis_web_storage_text("no-results", total == 0 ? (admin ? "No books yet. Add one: find it by "
			"its title, its author or an ISBN." : "No books yet. An administrator adds them.") :
			work->wanted ? "No book is wanted now." : "No book is in this state. Choose All to see every "
			"book."));
	} else {
		rows = g_new0(AxisWebTitleRow, work->page.facts->len);
		for (i = 0; i < work->page.facts->len; i++) {
			const AxisBookFacts *facts = g_ptr_array_index(work->page.facts, i);
			gchar *reason = NULL;
			AxisBookState state = axis_book_derive(facts, &reason);

			rows[i].href = book_href(facts->id);
			rows[i].title = facts->title;
			rows[i].year = facts->year;
			rows[i].kind = AXIS_META_KIND_BOOK;
			rows[i].provider = facts->poster_provider;
			rows[i].poster_ref = facts->poster_ref;
			rows[i].poster = g_ptr_array_index(work->posters, i);
			rows[i].mark = state_badge(state);
			rows[i].state = axis_book_state_label(state);
			rows[i].reason = reason;
			rows[i].facts = facts->authors;
			rows[i].quality = facts->authors;
			/* (Of the table alone, which has the column.) */
			rows[i].size = g_array_index(work->page.sizes, gint64, i);
			if (rows[i].size == 0)
				rows[i].size = -1;
			rows[i].added_us = facts->added_us;
			/* "Ann Example, 2019" above the name: a book is known by its
			 * author. */
			if (facts->authors != NULL)
				rows[i].line = facts->year > 0 ? g_strdup_printf("%s, %d", facts->authors, facts->year) :
					g_strdup(facts->authors);
		}
		ADD(content, axis_web_titles_new(work->view, "Book", "Author", rows, work->page.facts->len));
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
	ADD(content, axis_web_list_foot_new(&address, work->page.matching, work->page.facts->len, "book", "books", next,
		previous));
	if (work->page.facts->len > 0 && work->provider != NULL)
		ADD(content, axis_web_meta_attribution(work->provider));
	return axis_web_page_respond(request, work->wanted ? "Wanted books" : "Books", HTMX_NODE(content));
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
	/* The pager's "Previous page" names the start of that page too. */
	const gchar *before = htmx_request_get_query_param(request, "before");
	AxisBookState parsed;

	work->wanted = wanted;
	if (name != NULL && name[0] != '\0' && strlen(name) <= MAX_QUERY_BYTES && g_utf8_validate(name, -1, NULL))
		work->name = g_strstrip(g_strdup(name));
	if (state != NULL && axis_book_state_from_name(state, &parsed))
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
		work->filter = axis_web_list_filter_new(request, AXIS_WEB_FILTER_AUTHOR | AXIS_WEB_FILTER_SERIES);
	return axis_books_web_dispatch(user_data, request, list_run, list_done, work, list_work_free);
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
	AxisBooks *self,
	gpointer   data
){
	HistoryWork *work = data;

	(void)axis_books_history(self, 0, work->before, HISTORY_PAGE, &work->events, &work->error);
}

static const AxisWebColumn history_columns[] = {
	{ "When", AXIS_WEB_COL_DATE },
	{ "Book", AXIS_WEB_COL_NAME },
	{ "What", AXIS_WEB_COL_WIDE },
	{ "By", AXIS_WEB_COL_TEXT },
	{ NULL, 0 }
};

static HtmxNode *
history_table(
	const GPtrArray *events,
	gboolean         with_book
){
	static const AxisWebColumn own_columns[] = {
		{ "When", AXIS_WEB_COL_DATE },
		{ "What", AXIS_WEB_COL_WIDE },
		{ "By", AXIS_WEB_COL_TEXT },
		{ NULL, 0 }
	};
	HtmxNode *table = with_book ? axis_web_table_new("book-history", history_columns) :
		axis_web_table_new("book-own-history", own_columns);
	HtmxTbody *body = htmx_tbody_new();
	guint i;

	for (i = 0; i < events->len; i++) {
		const AxisBookEvent *event = g_ptr_array_index(events, i);
		g_autofree gchar *when = axis_web_storage_format_time(event->created_us, "");
		HtmxTr *row = htmx_tr_new();

		ADD(row, htmx_td_new_with_text(when));
		if (with_book) {
			HtmxTd *cell = htmx_td_new();
			HtmxBdi *name = htmx_bdi_new();

			htmx_node_set_text_content(HTMX_NODE(name), event->title);
			if (event->book_id > 0) {
				g_autofree gchar *href = book_href(event->book_id);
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
	AxisBooks   *self,
	HtmxRequest *request,
	gpointer     data
){
	HistoryWork *work = data;
	g_autoptr(HtmxDiv) content = htmx_div_new();

	if (work->error != NULL)
		return axis_web_internal_error(request, work->error);
	ADD(content, heading(1, "Book history"));
	ADD(content, axis_web_page_intro("What Axis did for books, the latest first: added, changed and removed, and "
		"who did it."));
	if (work->events->len == 0) {
		ADD(content, axis_web_storage_text("no-results", "Nothing yet."));
	} else {
		ADD(content, history_table(work->events, TRUE));
		if (work->events->len == HISTORY_PAGE) {
			const AxisBookEvent *last = g_ptr_array_index(work->events, work->events->len - 1);
			g_autofree gchar *href = g_strdup_printf("/books/history?before=%" G_GINT64_FORMAT, last->id);
			/* The history is paged by a cursor, over more rows than are counted. */
			HtmxNode *pager = axis_web_pager_cursor_new(work->before > 0 ? "/books/history" : NULL, NULL, href);

			ADD(content, pager);
		}
	}
	return axis_web_page_respond(request, "Book history", HTMX_NODE(content));
}

static HtmxResponse *
handle_history(HtmxRequest *request, GHashTable *params, gpointer user_data)
{
	HistoryWork *work = g_new0(HistoryWork, 1);

	work->before = number_of(htmx_request_get_query_param(request, "before"));
	return axis_books_web_dispatch(user_data, request, history_run, history_done, work, history_work_free);
}

/* ── A book's page ──────────────────────────────────────────────── */

typedef struct
{
	gint64                 id;
	AxisBookFacts         *facts;
	AxisMetaTitleAnswer    answer;
	gchar                 *poster;
	GPtrArray             *events;
	GPtrArray             *profiles;
	GPtrArray             *folders;
	AxisAcquireSearchInfo *search;		/* (nullable) its last automatic search */
	GPtrArray             *candidates;	/* AxisAcquireCandidate: that search's releases */
	GPtrArray             *blocks;		/* (nullable) AxisAcquireBlock: its blocklist, for an administrator */
	gboolean               searches;	/* this Axis searches for books */
	gboolean               admin;
	gboolean               may_read;	/* reads, downloads and sends books (axis-books-read.c) */
	gint64                 user_id;
	AxisWeb               *web;		/* the shell: borrowed */
	AxisWebActionRun      *actions;		/* what the other modules say of the work (a request for it) */
	AxisBooksReadOffer     offer;
	AxisBooksSendOffer     send;	/* Send to Kindle (axis-books-mail.c) */
	gchar                 *username;
	AxisBooksBookFollows   follows;	/* its series and authors, and the follow that added it */
	GError                *error;
} BookWork;

static void
book_work_free(gpointer data)
{
	BookWork *work = data;

	axis_book_facts_free(work->facts);
	axis_meta_title_answer_clear(&work->answer);
	g_free(work->poster);
	g_clear_pointer(&work->events, g_ptr_array_unref);
	g_clear_pointer(&work->profiles, g_ptr_array_unref);
	g_clear_pointer(&work->folders, g_ptr_array_unref);
	g_clear_pointer(&work->search, axis_acquire_search_info_free);
	g_clear_pointer(&work->candidates, g_ptr_array_unref);
	g_clear_pointer(&work->blocks, g_ptr_array_unref);
	axis_books_read_offer_clear(&work->offer);
	axis_books_send_offer_clear(&work->send);
	g_free(work->username);
	axis_web_actions_run_free(work->actions);
	axis_books_book_follows_clear(&work->follows);
	g_clear_error(&work->error);
	g_free(work);
}

static void
book_run(
	AxisBooks *self,
	gpointer   data
){
	BookWork *work = data;
	g_autoptr(GError) local = NULL;

	if (!axis_books_get(self, work->id, &work->facts, &work->error) || work->facts == NULL)
		return;
	/* What is stored is shown at once; a stale record is fetched again in
	 * the background, for the next time. */
	if (!axis_meta_get_title_for(self->meta, work->admin ? 0 : work->user_id, work->facts->title_id, 0, &work->answer,
	        &local))
		g_debug("books: the record of book %" G_GINT64_FORMAT " could not be read: %s", work->id, local->message);
	if (work->answer.title != NULL)
		work->poster = axis_meta_artwork_find(self->meta, axis_meta_title_poster_provider(work->answer.title),
			work->answer.title->poster_ref, AXIS_META_ART_POSTER, TRUE);
	if (!axis_books_history(self, work->id, 0, BOOK_HISTORY, &work->events, &work->error) ||
	    !axis_books_book_follows(self, work->id, work->facts->title_id, &work->follows, &work->error))
		return;
	work->searches = axis_books_get_acquire(self) != NULL;
	if (!axis_books_get_search(self, work->id, FALSE, &work->search, &work->candidates, NULL, &work->error))
		return;
	if (work->admin && (!axis_books_profiles(self, &work->profiles, &work->error) ||
	    !axis_books_folders(self, &work->folders, &work->error) ||
	    !axis_books_blocklist(self, work->id, &work->blocks, &work->error)))
		return;
	/* Read and Download, for a person who may, when it has a file Axis
	 * keeps. */
	if (work->may_read && work->facts->has_file &&
	    !axis_books_read_offer(self, work->id, work->user_id, &work->offer, &work->error))
		return;
	/* Send to Kindle, for the same people. */
	if (work->may_read) {
		AxisBooksPerson who;

		memset(&who, 0, sizeof(who));
		who.id = work->user_id;
		who.name = work->username;
		who.admin = work->admin;
		who.may = TRUE;
		if (!axis_books_send_offer(self, work->id, &who, &work->send, &work->error))
			return;
	}
	if (work->answer.title != NULL && work->web != NULL) {
		g_autoptr(GPtrArray) shown = g_ptr_array_new();

		g_ptr_array_add(shown, work->answer.title);
		work->actions = axis_web_actions_collect(axis_web_get_actions(work->web), shown, AXIS_WEB_ACTION_OWN_PAGE);
	}
}

/* "EPUB" for a stored format word. */
static const gchar *
release_format(const gchar *quality)
{
	return axis_books_judge()->label(quality);
}

/* What its last automatic search found, each release with its verdict:
 * taken, acceptable, or why not. */
static HtmxNode *
releases_card(
	HtmxRequest *request,
	BookWork    *work
){
	static const AxisWebColumn columns[] = {
		{ "Release", AXIS_WEB_COL_NAME },
		{ "Format", AXIS_WEB_COL_TEXT },
		{ "Size", AXIS_WEB_COL_NUMBER },
		{ "From", AXIS_WEB_COL_TEXT },
		{ "Verdict", AXIS_WEB_COL_WIDE },
		{ NULL, 0 }
	};
	HtmxNode *card = card_new("Releases");
	const AxisAcquireSearchInfo *s = work->search;
	HtmxNode *table;
	HtmxTbody *body;
	guint i;

	htmx_element_set_id(HTMX_ELEMENT(card), "releases");
	if (work->admin && work->searches) {
		HtmxDiv *actions = htmx_div_new();

		htmx_element_add_class(HTMX_ELEMENT(actions), "film-actions");
		if (work->facts->root_id != 0) {
			g_autofree gchar *action = g_strdup_printf("/books/%" G_GINT64_FORMAT "/search", work->id);
			HtmxForm *form = post_form(request, action);

			ADD(form, submit_button("Search now", "button-primary"));
			ADD(actions, form);
		}
		ADD(actions, axis_web_manual_button(request, "/books", work->id, "book", 0, "Manual search"));
		ADD(card, actions);
		if (work->facts->root_id == 0)
			ADD(card, words_with_link(HTMX_NODE(htmx_p_new()), "Search now needs a library folder for the book: ",
				"#settings", "choose one under Settings", ". A manual search lists what the indexers have without "
				"one."));
		ADD(card, axis_web_storage_text("help", "Search now asks the indexers that offer books at once and takes the "
			"best release the format profile accepts. A manual search lists every release they answered, with why "
			"each is or is not taken, and grabs nothing by itself."));
	}
	if (!work->searches) {
		ADD(card, axis_web_storage_text(NULL, "This Axis does not search for books."));
		return card;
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
	table = axis_web_table_new("book-releases", columns);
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

			if (r->text == NULL)
				continue;
			g_string_append_printf(verdict, "%s%c%s%s", verdict->len > 0 ? " " : "", g_ascii_toupper(r->text[0]),
				r->text + 1, g_str_has_suffix(r->text, ".") ? "" : ".");
		}
		if (verdict->len == 0)
			g_string_append(verdict, c->match_text != NULL ? c->match_text : "Not taken.");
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

/* The releases no search takes for this book, each with a way to take it
 * off. */
static HtmxNode *
blocklist_card(
	HtmxRequest *request,
	BookWork    *work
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
		ADD(card, axis_web_storage_text(NULL, "No release of this book is on the blocklist."));
		return card;
	}
	ADD(card, axis_web_storage_text("help", "No search takes these again, from any indexer. Taking one off lets a "
		"search take it; nothing is downloaded by that alone."));
	table = axis_web_table_new("book-blocklist", columns);
	body = htmx_tbody_new();
	for (i = 0; i < work->blocks->len; i++) {
		const AxisAcquireBlock *block = g_ptr_array_index(work->blocks, i);
		g_autofree gchar *when = axis_web_storage_format_time(block->created_us, "");
		g_autofree gchar *action = g_strdup_printf("/books/%" G_GINT64_FORMAT "/blocklist/%" G_GINT64_FORMAT
			"/remove", work->id, block->id);
		g_autofree gchar *words = axis_acquire_block_words(block->reason, block->created_by);
		/* A fake release's text says so itself (block-fake-releases). */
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

static const gchar *
format_label(const gchar *format)
{
	if (g_strcmp0(format, "ebook") == 0)
		return "Ebook";
	if (g_strcmp0(format, "print") == 0)
		return "Print";
	if (g_strcmp0(format, "audio") == 0)
		return "Audio";
	return "";
}

static HtmxNode *
editions_card(const AxisMetaBook *book)
{
	static const AxisWebColumn columns[] = {
		{ "ISBN-13", AXIS_WEB_COL_CODE },
		{ "Title", AXIS_WEB_COL_NAME },
		{ "Format", AXIS_WEB_COL_TEXT },
		{ "Language", AXIS_WEB_COL_TEXT },
		{ "Publisher", AXIS_WEB_COL_TEXT },
		{ "Published", AXIS_WEB_COL_TEXT },
		{ NULL, 0 }
	};
	HtmxNode *card = card_new("Editions");
	guint n = book != NULL && book->editions != NULL ? book->editions->len : 0;
	guint i;

	htmx_element_set_id(HTMX_ELEMENT(card), "editions");
	ADD(card, axis_web_storage_text("help", "The editions the details provider lists. Axis keeps them to recognise "
		"a file of this book later; it never looks for one edition."));
	if (n == 0) {
		ADD(card, axis_web_storage_text(NULL, "No edition is known yet."));
		return card;
	}
	{
		HtmxNode *table = axis_web_table_new("book-editions", columns);
		HtmxTbody *body = htmx_tbody_new();

		for (i = 0; i < n; i++) {
			const AxisMetaBookEdition *edition = g_ptr_array_index(book->editions, i);
			g_autofree gchar *date = axis_book_date_text(edition->date, edition->precision);
			HtmxTr *row = htmx_tr_new();
			HtmxTd *isbn = htmx_td_new();

			if (edition->isbn13 != NULL)
				ADD(isbn, htmx_code_new_with_text(edition->isbn13));
			ADD(row, isbn);
			ADD(row, htmx_td_new_with_text(edition->title != NULL ? edition->title : ""));
			ADD(row, htmx_td_new_with_text(format_label(edition->format)));
			ADD(row, htmx_td_new_with_text(edition->language != NULL ? edition->language : ""));
			ADD(row, htmx_td_new_with_text(edition->publisher != NULL ? edition->publisher : ""));
			ADD(row, htmx_td_new_with_text(date != NULL ? date : ""));
			ADD(body, row);
		}
		ADD(table, body);
		ADD(card, table);
	}
	return card;
}

static HtmxNode *
settings_card(
	HtmxRequest *request,
	BookWork    *work
){
	HtmxNode *card = card_new("Settings");
	g_autofree gchar *action = g_strdup_printf("/books/%" G_GINT64_FORMAT "/edit", work->id);
	HtmxForm *form = post_form(request, action);

	htmx_element_set_id(HTMX_ELEMENT(card), "settings");
	ADD(form, profile_field(work->profiles, work->facts->profile_id, "book-profile"));
	ADD(form, folder_field(work->folders, work->facts->root_id, "book-root"));
	ADD(form, axis_web_storage_checkbox_full("book-monitored", "Monitored: Axis looks for it", "monitored", FALSE,
		work->facts->monitored));
	ADD(form, submit_button("Save", "button-primary"));
	ADD(card, form);
	return card;
}

/* (Stage 2.)  The book's file handed to an ingest folder: where, when,
 * whether it was taken, and for an administrator "Take it back" while it
 * waits.  Axis keeps no copy of a book handed over, so the page offers no
 * file of it. */
static HtmxNode *
handover_card(
	HtmxRequest *request,
	BookWork    *work
){
	const AxisBookFacts *facts = work->facts;
	HtmxNode *card = card_new("Handed over");
	HtmxNode *lines = axis_web_browser_facts_new();
	g_autofree gchar *at = axis_book_time_text(facts->handover_us);
	gboolean taken = g_strcmp0(facts->handover_state, "taken") == 0;

	htmx_element_set_id(HTMX_ELEMENT(card), "handover");
	axis_web_browser_fact(lines, "Ingest folder", facts->handover_folder != NULL ? facts->handover_folder : "?");
	axis_web_browser_fact(lines, "File name", facts->handover_name != NULL ? facts->handover_name : "?");
	axis_web_browser_fact(lines, "Handed over", at);
	if (taken) {
		g_autofree gchar *when = axis_book_time_text(facts->handover_taken_us);

		axis_web_browser_fact(lines, "Taken", when);
	} else {
		axis_web_browser_fact(lines, "Taken", g_strcmp0(facts->handover_state, "not_taken") == 0 ?
			"Not yet, and it has waited longer than Axis waits before it says so" : "Not yet: Axis looks every minute "
			"for the first hour, then every hour");
	}
	ADD(card, lines);
	ADD(card, axis_web_storage_text("help", taken ?
		"The library application took the file: the book is read there, and Axis keeps no copy of it. \"Taken\" says "
		"only that the application processed the file; whether it added the book, converted it or set it aside as "
		"failed is for the application to say." :
		"Axis keeps no copy of a book it hands over: once the library application takes the file, the book is read "
		"there."));
	ADD(card, guide_line("How the hand-over works, and what the library application needs to take files from the "
		"folder, is in the guide "));
	if (work->admin && !taken) {
		g_autofree gchar *action = g_strdup_printf("/books/%" G_GINT64_FORMAT "/take-back", work->id);
		HtmxForm *form = post_form(request, action);

		ADD(card, axis_web_storage_text("help", "Take it back moves Axis's file, while it is still the one handed over, "
			"from the ingest folder into the recycle folder of its disk, where it is deleted after the retention time; "
			"the book is wanted again. If the application has taken it meanwhile, nothing is moved."));
		ADD(form, submit_button("Take it back", NULL));
		ADD(card, form);
	}
	return card;
}

static HtmxNode *
remove_card(
	HtmxRequest *request,
	BookWork    *work
){
	HtmxNode *card = card_new("Remove");
	g_autofree gchar *action = g_strdup_printf("/books/%" G_GINT64_FORMAT "/remove", work->id);
	HtmxForm *form = post_form(request, action);

	htmx_element_set_id(HTMX_ELEMENT(card), "remove");
	ADD(card, axis_web_storage_text("help", "Axis stops managing this book. Its details stay known, and its "
		"history keeps its name. A download of it already sent stays at its download client, and Axis no longer "
		"follows it."));
	ADD(form, axis_web_storage_checkbox("book-remove-confirm", "Yes, remove it from Books", "confirm", TRUE));
	ADD(form, submit_button("Remove", "button-danger"));
	ADD(card, form);
	return card;
}

/* "Saltmere Cycle, book 3", one per series, main series first:
 * "books 1-3" for a range, the name alone without a place. */
static gchar *
series_text(const AxisMetaBook *book)
{
	g_autoptr(GString) text = g_string_new(NULL);
	guint i;

	for (i = 0; i < book->series->len; i++) {
		const AxisMetaBookSeries *series = g_ptr_array_index(book->series, i);

		if (i > 0)
			g_string_append(text, "; ");
		g_string_append(text, series->name);
		if (series->position != NULL)
			g_string_append_printf(text, ", %s %s", strchr(series->position, '-') != NULL ? "books" : "book",
				series->position);
	}
	return g_strdup(text->str);
}

/* "From Hardcover, fetched 2026-12-15 10:15 UTC", with "(not refreshed:
 * ...)" when the provider did not answer this time. */
static gchar *
details_from(
	AxisMeta                  *meta,
	const AxisMetaTitleAnswer *answer
){
	const AxisMetaProviderInfo *info;
	g_autofree gchar *when = NULL;

	if (answer->title == NULL || answer->fetched_us <= 0)
		return NULL;
	info = axis_meta_provider_find(meta, answer->title->provider);
	when = axis_web_storage_format_time(answer->fetched_us, "");
	if (answer->saved && answer->problem != NULL)
		return g_strdup_printf("From %s, fetched %s (not refreshed: %s)", info != NULL ? info->label :
			answer->title->provider, when, answer->problem);
	return g_strdup_printf("From %s, fetched %s%s", info != NULL ? info->label : answer->title->provider, when,
		answer->stale ? " (to be refreshed)" : "");
}

/* One line of the Follow fact: "The series Saltmere Cycle: Follow this
 * series", or "...: followed (Open its follow)". */
static void
follow_line(
	HtmxNode                    *lines,
	const AxisBooksFollowTarget *target,
	AxisBooksFollowKind          kind,
	gboolean                     admin
){
	gboolean series = kind == AXIS_BOOKS_FOLLOW_SERIES;
	const gchar *path = series ? AXIS_BOOKS_SERIES_PATH : AXIS_BOOKS_AUTHORS_PATH;
	g_autofree gchar *before = g_strdup_printf("The %s %s: ", series ? "series" : "author", target->name);
	HtmxNode *line = HTMX_NODE(htmx_p_new());

	if (target->follow_id != 0) {
		g_autofree gchar *href = g_strdup_printf(AXIS_BOOKS_FOLLOW_PATH "/%" G_GINT64_FORMAT, target->follow_id);
		g_autofree gchar *text = g_strdup_printf("%sfollowed. ", before);

		ADD(lines, words_with_link(line, text, href, "Open its follow", "."));
	} else if (!admin) {
		g_object_unref(line);
		return;
	} else if (target->key == NULL) {
		g_autofree gchar *text = g_strdup_printf("%sHardcover does not know %s by a key, so Axis cannot follow %s.",
			before, series ? "this series" : "this author", series ? "it" : "them");

		ADD(lines, text_node(line, NULL, text));
	} else {
		g_autofree gchar *href = g_strdup_printf("%s/follow?%s=%" G_GINT64_FORMAT, path, series ? "series" : "author",
			target->id);

		ADD(lines, words_with_link(line, before, href, series ? "Follow this series" : "Follow this author", NULL));
	}
}

/* The follows of a book's page: which follow added it, the one Hardcover
 * no longer lists it in, and beside each of its series and authors whether
 * a follow follows it, or (an administrator's) Follow this series. */
static void
follow_facts(
	HtmxNode *facts,
	BookWork *work
){
	HtmxNode *lines = HTMX_NODE(htmx_div_new());
	gboolean any = FALSE;
	guint i;

	if (work->follows.added_by != NULL) {
		g_autofree gchar *href = g_strdup_printf(AXIS_BOOKS_FOLLOW_PATH "/%" G_GINT64_FORMAT, work->follows.added_by_id);
		g_autofree gchar *text = g_strdup_printf("The follow of %s. ", work->follows.added_by);

		axis_web_browser_fact_node(facts, "Added by", words_with_link(HTMX_NODE(htmx_span_new()), text, href,
			"Open the follow", "."));
	}
	if (work->follows.gone != NULL) {
		g_autofree gchar *text = g_strdup_printf("Hardcover no longer lists it in the series %s; it stays in Books.",
			work->follows.gone);

		axis_web_browser_fact(facts, "No longer listed", text);
	}
	for (i = 0; work->follows.series != NULL && i < work->follows.series->len; i++) {
		guint before = g_list_length(htmx_node_get_children(lines));

		follow_line(lines, g_ptr_array_index(work->follows.series, i), AXIS_BOOKS_FOLLOW_SERIES, work->admin);
		any = any || g_list_length(htmx_node_get_children(lines)) > before;
	}
	for (i = 0; work->follows.authors != NULL && i < work->follows.authors->len; i++) {
		guint before = g_list_length(htmx_node_get_children(lines));

		follow_line(lines, g_ptr_array_index(work->follows.authors, i), AXIS_BOOKS_FOLLOW_AUTHOR, work->admin);
		any = any || g_list_length(htmx_node_get_children(lines)) > before;
	}
	if (any)
		axis_web_browser_fact_node(facts, "Follow", lines);
	else
		g_object_unref(lines);
}

static HtmxResponse *
book_done(
	AxisBooks   *self,
	HtmxRequest *request,
	gpointer     data
){
	BookWork *work = data;
	g_autoptr(HtmxDiv) content = htmx_div_new();
	g_autofree gchar *reason = NULL;
	g_autofree gchar *published = NULL;
	g_autofree gchar *added = NULL;
	const AxisMetaTitle *title;
	AxisBookState state;
	HtmxNode *facts;
	HtmxDiv *head;
	HtmxDiv *words;

	if (work->error != NULL)
		return axis_web_internal_error(request, work->error);
	if (work->facts == NULL)
		return axis_web_error_respond(request, 404, "Not found", "There is no such book.");
	title = work->answer.title;
	state = axis_book_derive(work->facts, &reason);

	htmx_element_add_class(HTMX_ELEMENT(content), "title-page");
	/* Opened from the search results: back to them, at its card. */
	{
		HtmxNode *back = axis_web_back_line_new(request, work->facts->title_id);

		if (back != NULL)
			ADD(content, back);
	}
	{
		HtmxNode *notice = done_notice(request);

		if (notice != NULL)
			ADD(content, notice);
	}
	head = htmx_div_new();
	htmx_element_add_class(HTMX_ELEMENT(head), "title-head");
	if (title != NULL)
		ADD(head, axis_web_meta_poster_new(title, work->poster, TRUE, 0));
	words = htmx_div_new();
	htmx_element_add_class(HTMX_ELEMENT(words), "title-words");
	{
		HtmxHeading *h1 = htmx_h1_new();
		HtmxBdi *name = htmx_bdi_new();

		htmx_node_set_text_content(HTMX_NODE(name), work->facts->title);
		ADD(h1, name);
		ADD(words, h1);
	}
	if (work->facts->subtitle != NULL && !axis_web_description_heading_has(work->facts->title, work->facts->subtitle))
		ADD(words, text_node(HTMX_NODE(htmx_p_new()), "title-subtitle", work->facts->subtitle));
	if (work->facts->authors != NULL) {
		g_autofree gchar *by = g_strdup_printf("by %s", work->facts->authors);

		ADD(words, text_node(HTMX_NODE(htmx_p_new()), "title-people", by));
	}
	{
		HtmxP *line = htmx_p_new();

		htmx_element_add_class(HTMX_ELEMENT(line), "state-line");
		ADD(line, state_badge(state));
		ADD(line, text_node(HTMX_NODE(htmx_span_new()), "state-reason", reason));
		ADD(words, line);
	}
	/* Request, for a person who may ask for it, and what became of one. */
	if (work->actions != NULL && title != NULL) {
		HtmxNode *actions = axis_web_actions_render(work->actions, request, AXIS_WEB_ACTION_OWN_PAGE, title);

		if (actions != NULL)
			ADD(words, actions);
	}
	ADD(head, words);
	ADD(content, head);

	facts = axis_web_browser_facts_new();
	published = axis_book_date_text(work->facts->published, work->facts->precision);
	axis_web_browser_fact(facts, "First published", published != NULL ? published : "Not known");
	axis_web_browser_fact(facts, "Format profile", work->facts->profile);
	if (work->facts->root != NULL && work->facts->root_ingest) {
		g_autofree gchar *text = g_strdup_printf("%s, an ingest folder: Axis hands the book's file to the library "
			"application that watches it, and keeps no copy", work->facts->root);

		axis_web_browser_fact(facts, "Library folder", text);
	} else if (work->facts->root != NULL) {
		axis_web_browser_fact(facts, "Library folder", work->facts->root);
	} else if (!work->admin) {
		axis_web_browser_fact(facts, "Library folder", "None yet: a book can wait without one, and needs one before "
			"Axis searches for it");
	} else if (work->folders != NULL && work->folders->len > 0) {
		/* There is one to choose, on this page. */
		axis_web_browser_fact_node(facts, "Library folder", words_with_link(HTMX_NODE(htmx_span_new()),
			"None yet: a book can wait without one, and needs one before Axis searches for it. ", "#settings",
			"Choose one under Settings", "."));
	} else {
		axis_web_browser_fact_node(facts, "Library folder", words_with_link(HTMX_NODE(htmx_span_new()),
			"None yet: a book can wait without one, and needs one before Axis searches for it. ",
			axis_ready_item_href(AXIS_READY_BOOKS_ROOT), axis_ready_item_action(AXIS_READY_BOOKS_ROOT),
			": open a disk under Storage and add a library folder whose \"What it holds\" is Books."));
	}
	axis_web_browser_fact(facts, "Monitored", work->facts->monitored ? "Yes" : "No");
	if (work->facts->has_file) {
		g_autofree gchar *text = g_strdup_printf("%s, in %s", work->facts->file_path != NULL ?
			work->facts->file_path : "?", work->facts->file_root != NULL ? work->facts->file_root : "its library folder");

		axis_web_browser_fact(facts, "File", text);
	}
	if (work->facts->grab_id != 0) {
		g_autofree gchar *text = g_strdup_printf("%s, %s", work->facts->grab_release != NULL ?
			work->facts->grab_release : "a release", work->facts->grab_completed ? "downloaded: its import checks the "
			"file and files it" : "at its download client");

		axis_web_browser_fact_node(facts, "Download", words_with_link(HTMX_NODE(htmx_span_new()), text, "/downloads",
			" (Downloads)", NULL));
	}
	/* The import that is blocked: what it says, and the way to it (where
	 * what the file says of itself is shown, and where it is resolved). */
	if (work->facts->import_id != 0) {
		g_autofree gchar *href = g_strdup_printf("/imports/%" G_GINT64_FORMAT, work->facts->import_id);
		g_autofree gchar *text = g_strdup_printf("Blocked: %s ", work->facts->import_reason != NULL ?
			work->facts->import_reason : "a person must decide.");

		axis_web_browser_fact_node(facts, "Import", words_with_link(HTMX_NODE(htmx_span_new()), text, href,
			"Open the import", "."));
	}
	if (work->facts->searches_unfound > 0) {
		g_autofree gchar *text = g_strdup_printf("%d in a row without an acceptable release",
			work->facts->searches_unfound);

		axis_web_browser_fact(facts, "Searches", text);
	}
	added = axis_web_storage_format_time(work->facts->added_us, "");
	if (work->facts->added_by != NULL) {
		g_autofree gchar *text = g_strdup_printf("%s, by %s", added, work->facts->added_by);

		axis_web_browser_fact(facts, "Added", text);
	} else {
		axis_web_browser_fact(facts, "Added", added);
	}
	if (title != NULL && title->book != NULL && title->book->series != NULL && title->book->series->len > 0) {
		g_autofree gchar *places = series_text(title->book);

		axis_web_browser_fact(facts, "Series", places);
	}
	follow_facts(facts, work);
	if (title != NULL) {
		HtmxNode *ids = axis_web_meta_id_links(title);
		g_autofree gchar *from = details_from(self->meta, &work->answer);

		if (ids != NULL)
			axis_web_browser_fact_node(facts, "Known as", ids);
		if (from != NULL)
			axis_web_browser_fact(facts, "Details", from);
	}
	{
		HtmxNode *card = card_new("About this book");

		if (title != NULL && title->overview != NULL)
			ADD(card, axis_web_description_new(title->overview));
		ADD(card, facts);
		/* An ingest folder needs the library application set up: where it
		 * says how. */
		if (work->facts->root_ingest && work->facts->handover_id == 0)
			ADD(card, guide_line("How the hand-over works, and what the library application needs to take files from "
				"the folder, is in the guide "));
		/* Its row of actions: what edits it (the settings card, on this page;
		 * named for the card, to save room, as on a movie's and a series'
		 * page). */
		if (work->admin) {
			g_autoptr(AxisWebActionRow) row = axis_web_action_row_new(request);

			axis_web_action_row_set_small(row);
			axis_web_action_row_link(row, AXIS_WEB_ACTION_PLAIN, "#settings", "Book settings");
			ADD(card, axis_web_action_row_end(g_steal_pointer(&row)));
		}
		ADD(content, card);
	}
	if (work->facts->handover_id != 0)
		ADD(content, handover_card(request, work));
	if (work->may_read && work->offer.has_file) {
		HtmxNode *actions = NULL;

		/* An administrator's Try the EPUB copy again, or Make an EPUB copy
		 * (stage 2c). */
		if (work->admin && work->offer.family && (work->offer.may_try_again || work->offer.may_make)) {
			g_autofree gchar *action = g_strdup_printf("/books/%" G_GINT64_FORMAT "/convert", work->id);
			HtmxForm *form = post_form(request, action);

			ADD(form, submit_button(work->offer.may_try_again ? "Try the EPUB copy again" : "Make an EPUB copy", NULL));
			actions = HTMX_NODE(form);
		}
		ADD(content, axis_books_read_offer_card(work->id, &work->offer, actions));
	}
	if (work->may_read) {
		HtmxNode *card = axis_books_mail_card(request, work->id, &work->send);

		if (card != NULL)
			ADD(content, card);
	}
	ADD(content, releases_card(request, work));
	ADD(content, editions_card(title != NULL ? title->book : NULL));
	if (work->admin) {
		ADD(content, settings_card(request, work));
		if (work->searches)
			ADD(content, blocklist_card(request, work));
		ADD(content, remove_card(request, work));
	}
	{
		HtmxNode *card = card_new("History");

		htmx_element_set_id(HTMX_ELEMENT(card), "history");
		if (work->events->len == 0)
			ADD(card, axis_web_storage_text(NULL, "Nothing yet."));
		else
			ADD(card, history_table(work->events, FALSE));
		ADD(content, card);
	}
	/* Whoever gave the details and the cover is named, as their terms ask:
	 * the record's provider, and the cover's when it is another (Open
	 * Library's cover of a work Hardcover's record made). */
	{
		const gchar *details = title != NULL ? title->provider : work->facts->provider;
		const gchar *cover = title != NULL ? axis_meta_title_poster_provider(title) : work->facts->poster_provider;
		HtmxNode *named = attribution(self->meta, details);

		if (named != NULL)
			ADD(content, named);
		if (title != NULL && title->poster_ref != NULL && g_strcmp0(cover, details) != 0 &&
		    (named = attribution(self->meta, cover)) != NULL)
			ADD(content, named);
	}
	return axis_web_page_respond(request, work->facts->title, HTMX_NODE(content));
}

static HtmxResponse *
handle_book(HtmxRequest *request, GHashTable *params, gpointer user_data)
{
	BookWork *work;
	gint64 id = param_id(params);

	if (id <= 0)
		return axis_web_error_respond(request, 404, "Not found", "There is nothing at this address.");
	work = g_new0(BookWork, 1);
	work->id = id;
	work->admin = axis_web_request_is_admin(request);
	work->may_read = axis_web_request_may_handle_books(request);
	work->user_id = axis_web_request_get_user_id(request);
	work->username = g_strdup(axis_web_request_get_username(request));
	work->web = axis_web_from_request(request);
	return axis_books_web_dispatch(user_data, request, book_run, book_done, work, book_work_free);
}

/* ── Adding a book ──────────────────────────────────────────────── */

typedef struct
{
	gchar                      *query;
	gchar                      *isbn;	/* the query as an ISBN-13, when it is one */
	guint                       page;	/* of a search by words: 1 and on */
	gchar                      *from;	/* nullable: the provider that answered the first page */
	gboolean                    too_long;
	const AxisMetaProviderInfo *provider;
	AxisMetaSearchAnswer        answer;
	gchar                      *problem;
	gchar                      *fell_back;	/* nullable: the first provider did not answer */
	GPtrArray                  *posters;
	GHashTable                 *books;	/* title id -> book id */
	GPtrArray                  *profiles;
	GPtrArray                  *folders;
	GError                     *error;
} AddWork;

static void
add_work_free(gpointer data)
{
	AddWork *work = data;

	g_free(work->query);
	g_free(work->isbn);
	g_free(work->from);
	axis_meta_search_answer_clear(&work->answer);
	g_free(work->problem);
	g_free(work->fell_back);
	g_clear_pointer(&work->posters, g_ptr_array_unref);
	g_clear_pointer(&work->books, g_hash_table_unref);
	g_clear_pointer(&work->profiles, g_ptr_array_unref);
	g_clear_pointer(&work->folders, g_ptr_array_unref);
	g_clear_error(&work->error);
	g_free(work);
}

static void
add_run(
	AxisBooks *self,
	gpointer   data
){
	AddWork *work = data;
	g_autoptr(GError) local = NULL;
	g_autoptr(GArray) ids = NULL;
	gboolean ok;
	guint i;

	if (!axis_books_profiles(self, &work->profiles, &work->error) ||
	    !axis_books_folders(self, &work->folders, &work->error))
		return;
	work->provider = axis_books_provider(self);
	if (work->query == NULL || work->provider == NULL)
		return;
	/* A page after the first stays with the provider that answered the
	 * first: Open Library, when it answered because Hardcover did not, is
	 * asked again without asking Hardcover first. */
	if (work->from != NULL && strcmp(work->from, work->provider->name) != 0) {
		const AxisMetaProviderInfo *fallback = axis_books_fallback(self, work->provider);

		if (fallback != NULL && strcmp(work->from, fallback->name) == 0)
			work->provider = fallback;
	}
	if (work->isbn != NULL)
		ok = axis_meta_find(self->meta, work->provider->name, AXIS_META_KIND_BOOK, AXIS_META_ISBN_SCHEME, work->isbn,
			AXIS_BOOKS_META_WAIT_MS, &work->answer, &local);
	else
		ok = axis_meta_search_page(self->meta, work->provider->name, AXIS_META_KIND_BOOK, work->query, 0, work->page,
			AXIS_BOOKS_META_WAIT_MS, &work->answer, &local);
	/* Hardcover did not answer (it refused, the day's budget is spent, or
	 * the network failed): Open Library is asked, and the page says so. */
	if (ok && work->answer.saved && axis_books_fallback(self, work->provider) != NULL) {
		const AxisMetaProviderInfo *first = work->provider;
		g_autofree gchar *why = work->answer.problem != NULL ? g_strdup(work->answer.problem) : NULL;
		AxisMetaSearchAnswer other;

		work->provider = axis_books_fallback(self, first);
		memset(&other, 0, sizeof(other));
		if (work->isbn != NULL)
			ok = axis_meta_find(self->meta, work->provider->name, AXIS_META_KIND_BOOK, AXIS_META_ISBN_SCHEME,
				work->isbn, AXIS_BOOKS_META_WAIT_MS, &other, &local);
		else
			ok = axis_meta_search_page(self->meta, work->provider->name, AXIS_META_KIND_BOOK, work->query, 0,
				work->page, AXIS_BOOKS_META_WAIT_MS, &other, &local);
		if (ok) {
			axis_meta_search_answer_clear(&work->answer);
			work->answer = other;
			work->fell_back = why != NULL ? g_strdup_printf("%s did not answer (%s), so %s answered instead.",
				first->label, why, work->provider->label) : g_strdup_printf("%s did not answer, so %s answered "
				"instead.", first->label, work->provider->label);
		}
	}
	if (!ok) {
		if (!g_error_matches(local, AXIS_META_ERROR, AXIS_META_ERROR_INVALID)) {
			work->error = g_steal_pointer(&local);
			return;
		}
		work->problem = g_strdup(local->message);
		memset(&work->answer, 0, sizeof(work->answer));
		return;
	}
	work->posters = g_ptr_array_new_with_free_func(g_free);
	ids = g_array_new(FALSE, FALSE, sizeof(gint64));
	for (i = 0; work->answer.titles != NULL && i < work->answer.titles->len; i++) {
		const AxisMetaTitle *title = g_ptr_array_index(work->answer.titles, i);

		g_ptr_array_add(work->posters, axis_meta_artwork_find(self->meta, axis_meta_title_poster_provider(title),
			title->poster_ref, AXIS_META_ART_POSTER_SMALL, TRUE));
		if (title->id > 0)
			g_array_append_val(ids, title->id);
	}
	(void)axis_books_find_titles(self, ids, &work->books, &work->error);
}

/* The Add page's address for page @page of the search, with the provider
 * that answered. */
static gchar *
add_href(
	const AddWork *work,
	guint          page
){
	g_autofree gchar *q = g_uri_escape_string(work->query, NULL, TRUE);

	return g_strdup_printf("/books/add?q=%s&page=%u&from=%s", q, page, work->provider->name);
}

static gchar *
pager_href(
	guint    page,
	gpointer data
){
	return add_href(data, page);
}

/* What the provider counts, for the line above the results. */
static gchar *
count_text(const AddWork *work)
{
	g_autofree gchar *number = NULL;

	if (work->isbn != NULL || work->answer.total < 0)
		return work->page > 1 ? g_strdup_printf("Page %u of the results.", work->page) : NULL;
	number = axis_web_format_count((guint)MIN(work->answer.total, (gint64)G_MAXUINT));
	if (work->page > 1)
		return g_strdup_printf("%s found %s %s. This is page %u of them.", work->provider->label, number,
			work->answer.total == 1 ? "book" : "books", work->page);
	return g_strdup_printf("%s found %s %s.", work->provider->label, number, work->answer.total == 1 ? "book" :
		"books");
}

/* How many results a page of either provider holds (Open Library's
 * limit, and Hardcover's per_page in its search statement). */
#define SEARCH_PAGE_RESULTS AXIS_META_OPENLIBRARY_RESULTS

/* The pages of a search: numbered when the provider counts its results, as
 * far as Axis asks for them (the smaller of the provider's count and
 * %AXIS_META_BOOK_SEARCH_MAX_PAGE); First, Previous and Next when it does
 * not. */
static HtmxNode *
add_pager(const AddWork *work)
{
	HtmxDiv *foot = htmx_div_new();
	gboolean next = work->isbn == NULL && work->answer.more && work->page < AXIS_META_BOOK_SEARCH_MAX_PAGE;
	HtmxNode *pager = NULL;

	htmx_element_add_class(HTMX_ELEMENT(foot), "list-foot");
	if (work->isbn != NULL) {
		/* One book by its ISBN: no pages. */
	} else if (work->answer.total > 0 || (!work->answer.more && work->page > 1)) {
		guint pages = work->page;

		if (work->answer.more) {
			gint64 counted = (work->answer.total + SEARCH_PAGE_RESULTS - 1) / SEARCH_PAGE_RESULTS;

			pages = (guint)CLAMP(counted, (gint64)work->page + 1, (gint64)AXIS_META_BOOK_SEARCH_MAX_PAGE);
		}
		pager = axis_web_pager_new(work->page, pages, pager_href, (gpointer)work);
	} else if (work->page > 1 || next) {
		g_autofree gchar *first = work->page > 1 ? add_href(work, 1) : NULL;
		g_autofree gchar *back = work->page > 1 ? add_href(work, work->page - 1) : NULL;
		g_autofree gchar *forward = next ? add_href(work, work->page + 1) : NULL;

		pager = axis_web_pager_cursor_new(first, back, forward);
	}
	if (pager != NULL)
		ADD(foot, pager);
	return HTMX_NODE(foot);
}

static HtmxResponse *
add_done(
	AxisBooks   *self,
	HtmxRequest *request,
	gpointer     data
){
	AddWork *work = data;
	g_autoptr(HtmxDiv) content = htmx_div_new();
	HtmxForm *search = htmx_form_new();
	HtmxInput *box = htmx_input_new(HTMX_INPUT_SEARCH);
	HtmxLabel *label = htmx_label_new_for("books-q");
	guint n = work->answer.titles != NULL ? work->answer.titles->len : 0;
	guint i;

	if (work->error != NULL)
		return axis_web_internal_error(request, work->error);
	ADD(content, heading(1, "Add a book"));
	ADD(content, axis_web_page_intro("Find the book by its title, its author or an ISBN, and add it. A book is the "
		"work, whatever its edition: an ISBN finds the work of that edition."));

	htmx_element_set_attribute(HTMX_ELEMENT(search), "method", "get");
	htmx_element_set_attribute(HTMX_ELEMENT(search), "action", "/books/add");
	htmx_element_set_attribute(HTMX_ELEMENT(search), "role", "search");
	htmx_element_add_class(HTMX_ELEMENT(search), "inline-form");
	{
		HtmxDiv *field = htmx_div_new();

		htmx_element_add_class(HTMX_ELEMENT(field), "field");
		htmx_node_set_text_content(HTMX_NODE(label), "Title, author or ISBN");
		ADD(field, label);
		htmx_element_set_id(HTMX_ELEMENT(box), "books-q");
		htmx_input_set_name(box, "q");
		htmx_element_set_attribute(HTMX_ELEMENT(box), "maxlength", "200");
		if (work->query != NULL)
			htmx_input_set_value(box, work->query);
		ADD(field, box);
		ADD(search, field);
	}
	ADD(search, submit_button("Find", "button-primary"));
	ADD(content, search);

	if (work->too_long) {
		ADD(content, axis_web_storage_text("notice notice-warning", "That search is too long."));
		return axis_web_page_respond(request, "Add a book", HTMX_NODE(content));
	}
	if (work->query == NULL)
		return axis_web_page_respond(request, "Add a book", HTMX_NODE(content));
	if (work->provider == NULL) {
		ADD(content, axis_web_storage_text("notice notice-warning", "No books provider can answer now, so nothing "
			"can be found. The Book details page says why."));
		ADD(content, axis_web_browser_link("/books/details", "Open Book details"));
		return axis_web_page_respond(request, "Add a book", HTMX_NODE(content));
	}
	if (work->problem != NULL)
		ADD(content, axis_web_storage_text("notice notice-warning", work->problem));
	if (work->fell_back != NULL)
		ADD(content, axis_web_storage_text("notice notice-warning", work->fell_back));
	if (work->answer.saved) {
		g_autofree gchar *why = axis_web_meta_why_text(work->provider->label, work->answer.problem);

		ADD(content, axis_web_storage_text("notice notice-warning", why));
	}
	if (n == 0 && work->page > 1 && work->isbn == NULL) {
		ADD(content, axis_web_storage_text("no-results", "There are no more results."));
		ADD(content, add_pager(work));
		return axis_web_page_respond(request, "Add a book", HTMX_NODE(content));
	}
	if (n == 0) {
		g_autofree gchar *text = work->isbn != NULL ?
			g_strdup_printf("%s knows no book with the ISBN %s.", work->provider->label, work->isbn) :
			g_strdup_printf("Nothing matches \"%s\". Check the spelling, or try the author's name or an ISBN.",
				work->query);

		ADD(content, axis_web_storage_text("no-results", text));
		return axis_web_page_respond(request, "Add a book", HTMX_NODE(content));
	}
	{
		g_autofree gchar *count = count_text(work);

		if (count != NULL)
			ADD(content, axis_web_storage_text("list-count", count));
	}

	/* One form for the results: the choices once, an Add on each card. */
	{
		HtmxForm *form = post_form(request, "/books");
		HtmxDiv *choices = htmx_div_new();
		HtmxDiv *grid = htmx_div_new();

		htmx_element_set_id(HTMX_ELEMENT(form), "books-add");
		htmx_element_add_class(HTMX_ELEMENT(choices), "inline-form");
		ADD(choices, profile_field(work->profiles, 0, "add-profile"));
		ADD(choices, folder_field(work->folders, -1, "add-root"));
		ADD(choices, axis_web_storage_checkbox_full("add-monitored", "Monitored", "monitored", FALSE, TRUE));
		ADD(form, choices);
		htmx_element_add_class(HTMX_ELEMENT(grid), "title-grid");
		for (i = 0; i < n; i++) {
			const AxisMetaTitle *title = g_ptr_array_index(work->answer.titles, i);
			const gchar *poster = work->posters != NULL && i < work->posters->len ?
				g_ptr_array_index(work->posters, i) : NULL;
			const AxisBookFacts *book = work->books != NULL && title->id > 0 ?
				g_hash_table_lookup(work->books, &title->id) : NULL;
			HtmxNode *corner;

			if (book != NULL) {
				/* Managed already: its state and its page, never a second Add. */
				corner = state_mark_link(book);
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
			} else {
				corner = NULL;
			}
			ADD(grid, axis_web_meta_card_new_full(title, poster, corner, FALSE, NULL, NULL,
				axis_web_meta_book_lines(title)));
		}
		ADD(form, grid);
		ADD(content, form);
	}
	ADD(content, add_pager(work));
	ADD(content, axis_web_meta_attribution(work->provider));
	return axis_web_page_respond(request, "Add a book", HTMX_NODE(content));
}

static HtmxResponse *
handle_add_page(HtmxRequest *request, GHashTable *params, gpointer user_data)
{
	AddWork *work = g_new0(AddWork, 1);
	const gchar *raw = htmx_request_get_query_param(request, "q");
	const gchar *page = htmx_request_get_query_param(request, "page");
	const gchar *from = htmx_request_get_query_param(request, "from");

	/* A page the Add page links to; anything else is the first. */
	work->page = 1;
	if (page != NULL && strlen(page) <= 3 && page[strspn(page, "0123456789")] == '\0' && page[0] != '\0') {
		guint64 number = g_ascii_strtoull(page, NULL, 10);

		if (number >= 1 && number <= AXIS_META_BOOK_SEARCH_MAX_PAGE)
			work->page = (guint)number;
	}
	if (from != NULL && axis_meta_provider_name_valid(from))
		work->from = g_strdup(from);
	if (raw != NULL && (strlen(raw) > MAX_QUERY_BYTES || !g_utf8_validate(raw, -1, NULL))) {
		work->too_long = TRUE;
	} else {
		work->query = axis_meta_query_clean(raw);
		if (work->query != NULL && g_utf8_strlen(work->query, -1) < 2)
			g_clear_pointer(&work->query, g_free);
		if (work->query != NULL)
			work->isbn = axis_meta_isbn13_of(work->query);
		/* An ISBN finds one work: there are no pages. */
		if (work->isbn != NULL)
			work->page = 1;
	}
	return axis_books_web_dispatch(user_data, request, add_run, add_done, work, add_work_free);
}

/* ── The actions ────────────────────────────────────────────────── */

typedef enum
{
	ACT_ADD,
	ACT_EDIT,
	ACT_REMOVE,
	ACT_SEARCH,
	ACT_UNBLOCK,
	ACT_TAKE_BACK,
	ACT_CONVERT
} Act;

typedef struct
{
	Act            act;
	gint64         id;		/* the book (edit, remove, search, unblock) */
	AxisBooksAdd   add;
	gboolean       root_given;
	gchar         *user;
	gint64         book_id;		/* out: the book added, or the one managed already */
	gint64         entry_id;	/* unblock: the blocklist's entry */
	AxisBooksAsked asked;		/* out: search */
	gboolean       taken_already;	/* out: take back: the file was gone, taken */
	GError        *error;
} ActWork;

static void
act_work_free(gpointer data)
{
	ActWork *work = data;

	g_free(work->user);
	g_clear_error(&work->error);
	g_free(work);
}

static void
act_run(
	AxisBooks *self,
	gpointer   data
){
	ActWork *work = data;

	switch (work->act) {
	case ACT_ADD:
		/* No folder chosen (an Add from a card): the only one, when there is
		 * exactly one. */
		if (!work->root_given) {
			g_autoptr(GPtrArray) folders = NULL;

			if (!axis_books_folders(self, &folders, &work->error))
				return;
			if (folders->len == 1)
				work->add.root_id = ((const AxisBooksFolder *)g_ptr_array_index(folders, 0))->id;
		}
		(void)axis_books_add(self, &work->add, work->user, &work->book_id, &work->error);
		break;
	case ACT_EDIT:
		(void)axis_books_edit(self, work->id, work->add.profile_id, work->add.root_id, work->add.monitored, work->user,
			&work->error);
		break;
	case ACT_SEARCH:
		(void)axis_books_ask_search(self, work->id, FALSE, work->user, &work->asked, &work->error);
		break;
	case ACT_UNBLOCK:
		(void)axis_books_unblock(self, work->id, work->entry_id, work->user, &work->error);
		break;
	case ACT_TAKE_BACK:
		{
			g_autofree gchar *said = NULL;

			if (axis_books_take_back(self, work->id, work->user, &said, &work->error))
				work->taken_already = said != NULL && g_str_has_prefix(said, "The file was no longer");
		}
		break;
	case ACT_CONVERT:
		{
			gint64 conversion = 0;

			(void)axis_books_convert_ask_book(self, work->id, &conversion, &work->error);
		}
		break;
	default:
		(void)axis_books_remove(self, work->id, work->user, &work->error);
		break;
	}
}

static HtmxResponse *
act_done(
	AxisBooks   *self,
	HtmxRequest *request,
	gpointer     data
){
	ActWork *work = data;
	g_autofree gchar *location = NULL;
	const gchar *headings[] = { "Not added", "Not saved", "Not removed", "Not searched", "Not taken off",
		"Not taken back", "Not converted" };

	if (work->error != NULL) {
		g_autofree gchar *message = NULL;
		guint status;

		if (work->error->domain != AXIS_BOOKS_ERROR)
			return axis_web_internal_error(request, work->error);
		message = g_strdup_printf("%c%s.", g_ascii_toupper(work->error->message[0]), work->error->message + 1);
		if (work->error->code == AXIS_BOOKS_ERROR_EXISTS && work->book_id > 0) {
			/* Refused, with the way to the book that is managed. */
			g_autoptr(HtmxDiv) content = htmx_div_new();
			g_autofree gchar *href = book_href(work->book_id);
			HtmxResponse *response;
			HtmxP *line = htmx_p_new();

			ADD(content, heading(1, "Not added"));
			ADD(content, axis_web_storage_text(NULL, message));
			ADD(line, axis_web_browser_link(href, "Open the book"));
			ADD(content, line);
			response = axis_web_page_respond(request, "Not added", HTMX_NODE(content));
			htmx_response_set_status(response, 409);
			return response;
		}
		status = work->error->code == AXIS_BOOKS_ERROR_NOT_FOUND ? 404 :
			work->error->code == AXIS_BOOKS_ERROR_INVALID ? 400 : 409;
		return axis_web_error_respond(request, status, headings[work->act], message);
	}
	switch (work->act) {
	case ACT_ADD:
		axis_web_storage_audit(request, "book %" G_GINT64_FORMAT " added", work->book_id);
		location = book_href(work->book_id);
		return axis_web_place_redirect(request, location, "added", NULL);
	case ACT_EDIT:
		axis_web_storage_audit(request, "book %" G_GINT64_FORMAT " changed", work->id);
		location = book_href(work->id);
		return axis_web_place_redirect(request, location, "saved", "settings");
	case ACT_SEARCH:
		location = book_href(work->id);
		if (work->asked == AXIS_BOOKS_ASKED_QUEUED) {
			axis_web_storage_audit(request, "book %" G_GINT64_FORMAT " searched for now", work->id);
			return axis_web_place_redirect(request, location, "search-queued", "releases");
		}
		return axis_web_place_redirect(request, location, work->asked == AXIS_BOOKS_ASKED_RECENT ? "search-recent" :
			"search-in-hand", "releases");
	case ACT_UNBLOCK:
		axis_web_storage_audit(request, "book %" G_GINT64_FORMAT " blocklist entry %" G_GINT64_FORMAT " taken off",
			work->id, work->entry_id);
		location = book_href(work->id);
		return axis_web_place_redirect(request, location, "unblocked", "blocklist");
	case ACT_TAKE_BACK:
		axis_web_storage_audit(request, "book %" G_GINT64_FORMAT " handed-over file taken back", work->id);
		location = book_href(work->id);
		return axis_web_place_redirect(request, location, work->taken_already ? "taken-already" : "taken-back",
			"handover");
	case ACT_CONVERT:
		axis_web_storage_audit(request, "book %" G_GINT64_FORMAT " EPUB copy asked for", work->id);
		location = book_href(work->id);
		return axis_web_place_redirect(request, location, "convert-queued", "read");
	default:
		axis_web_storage_audit(request, "book %" G_GINT64_FORMAT " removed", work->id);
		return axis_web_place_redirect(request, "/books", "removed", NULL);
	}
}

static HtmxResponse *
start_act(
	HtmxRequest *request,
	GHashTable  *params,
	gpointer     user_data,
	Act          act
){
	ActWork *work = g_new0(ActWork, 1);
	const gchar *user = axis_web_request_get_username(request);
	const gchar *root = htmx_request_get_form_value(request, "root");

	work->act = act;
	work->user = g_strdup(user);
	work->add.title_id = number_of(htmx_request_get_form_value(request, "title"));
	work->add.profile_id = number_of(htmx_request_get_form_value(request, "profile"));
	work->root_given = root != NULL;
	work->add.root_id = number_of(root);
	work->add.monitored = axis_web_storage_form_yes(request, "monitored");
	switch (act) {
	case ACT_ADD:
		if (work->add.title_id <= 0) {
			act_work_free(work);
			return axis_web_error_respond(request, 400, "Not added", "Choose a book to add.");
		}
		/* An Add from a card has only the title: monitored, as the form's
		 * box is ticked by default. */
		if (htmx_request_get_form_value(request, "profile") == NULL)
			work->add.monitored = TRUE;
		break;
	case ACT_EDIT:
		work->id = param_id(params);
		if (work->id <= 0 || work->add.profile_id <= 0) {
			act_work_free(work);
			return axis_web_error_respond(request, 400, "Not saved", "Choose a format profile.");
		}
		break;
	case ACT_SEARCH:
		work->id = param_id(params);
		if (work->id <= 0) {
			act_work_free(work);
			return axis_web_error_respond(request, 404, "Not found", "There is no such book.");
		}
		break;
	case ACT_TAKE_BACK:
	case ACT_CONVERT:
		work->id = param_id(params);
		if (work->id <= 0) {
			act_work_free(work);
			return axis_web_error_respond(request, 404, "Not found", "There is no such book.");
		}
		break;
	case ACT_UNBLOCK:
		work->id = param_id(params);
		work->entry_id = number_of(g_hash_table_lookup(params, "entry"));
		if (work->id <= 0 || work->entry_id <= 0) {
			act_work_free(work);
			return axis_web_error_respond(request, 404, "Not found", "There is no such entry.");
		}
		break;
	default:
		work->id = param_id(params);
		if (work->id <= 0 || !axis_web_storage_form_yes(request, "confirm")) {
			act_work_free(work);
			return axis_web_error_respond(request, 400, "Not removed", "Tick the box to say that the book is to be "
				"removed.");
		}
		break;
	}
	return axis_books_web_dispatch(user_data, request, act_run, act_done, work, act_work_free);
}

static HtmxResponse *
handle_add(HtmxRequest *request, GHashTable *params, gpointer user_data)
{
	return start_act(request, params, user_data, ACT_ADD);
}

static HtmxResponse *
handle_edit(HtmxRequest *request, GHashTable *params, gpointer user_data)
{
	return start_act(request, params, user_data, ACT_EDIT);
}

static HtmxResponse *
handle_remove(HtmxRequest *request, GHashTable *params, gpointer user_data)
{
	return start_act(request, params, user_data, ACT_REMOVE);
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
handle_take_back(HtmxRequest *request, GHashTable *params, gpointer user_data)
{
	return start_act(request, params, user_data, ACT_TAKE_BACK);
}

static HtmxResponse *
handle_convert(HtmxRequest *request, GHashTable *params, gpointer user_data)
{
	return start_act(request, params, user_data, ACT_CONVERT);
}

/* ── A manual search (web/axis-web-manual.c) ────────────────────── */

static const AxisWebManualLevel manual_levels[] = {
	{ "book", FALSE },
	{ NULL, FALSE }
};

static gboolean
manual_hold(gpointer data)
{
	AxisBooks *self = data;

	if (self->stopping || self->pending >= AXIS_BOOKS_MAX_PENDING || self->acquire == NULL)
		return FALSE;
	axis_books_ref(self);
	self->pending++;
	return TRUE;
}

static void
manual_release(gpointer data)
{
	AxisBooks *self = data;

	self->pending--;
	axis_books_unref(self);
}

static guint
manual_status(const GError *error)
{
	if (error->domain != AXIS_BOOKS_ERROR)
		return 0;
	switch (error->code) {
	case AXIS_BOOKS_ERROR_NOT_FOUND:
		return 404;
	case AXIS_BOOKS_ERROR_INVALID:
		return 400;
	case AXIS_BOOKS_ERROR_FAILED:
		return 502;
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
	AxisBooks *self = data;
	g_autoptr(AxisBookFacts) facts = NULL;

	if (!axis_books_get(self, target->owner_id, &facts, error))
		return FALSE;
	if (facts == NULL) {
		g_set_error_literal(error, AXIS_BOOKS_ERROR, AXIS_BOOKS_ERROR_NOT_FOUND, "there is no such book");
		return FALSE;
	}
	read->title = facts->authors != NULL ? g_strdup_printf("%s by %s", facts->title, facts->authors) :
		g_strdup(facts->title);
	read->what = g_strdup("the book");
	read->back = book_href(facts->id);
	read->automatic = g_strdup_printf("/books/%" G_GINT64_FORMAT "#releases", facts->id);
	read->blocklist = g_strdup_printf("/books/%" G_GINT64_FORMAT "#blocklist", facts->id);
	/* (IRC's part before the search: an answer that comes in between is seen by
	 * the part's next look, and not missed.) */
	read->more_free = (GDestroyNotify)axis_books_irc_look_free;
	return axis_books_irc_look_read(self, target->owner_id, (AxisBooksIrcLook **)&read->more, error) &&
		axis_books_get_search(self, target->owner_id, TRUE, &read->search, &read->candidates, &read->running, error) &&
		axis_books_irc_where(self, read->candidates, &read->where, error);
}

/* The IRC source answers later than the others: its part of the page. */
static HtmxNode *
manual_more(
	HtmxRequest               *request,
	const AxisWebManualTarget *target,
	const AxisWebManualRead   *read
){
	/* (What the page lists: the last search that has ended.) */
	return read->more != NULL ? axis_books_irc_look_node(request, target->owner_id, read->more, read->search != NULL &&
		read->search->finished_us > 0 ? read->search->id : 0) : NULL;
}

static gboolean
manual_search(
	gpointer                   data,
	const AxisWebManualTarget *target,
	const gchar               *user,
	gboolean                  *created,
	GError                   **error
){
	AxisBooksAsked asked = AXIS_BOOKS_ASKED_IN_HAND;

	/* Nothing new while one is in hand or ended a moment ago. */
	*created = FALSE;
	if (!axis_books_ask_search(data, target->owner_id, TRUE, user, &asked, error))
		return FALSE;
	*created = asked == AXIS_BOOKS_ASKED_QUEUED;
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
	return axis_books_hand_preview(data, target->owner_id, candidate_id, preview, error);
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
	return axis_books_grab_by_hand(data, target->owner_id, candidate_id, ticks, user, grabbed, result, error);
}

static gboolean
manual_force_preview(
	gpointer                   data,
	const AxisWebManualTarget *target,
	gint64                     candidate_id,
	AxisAcquireHandPreview   **preview,
	GError                   **error
){
	return axis_books_force_preview(data, target->owner_id, candidate_id, preview, error);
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
	return axis_books_grab_by_force(data, target->owner_id, candidate_id, ticks, user, grabbed, result, error);
}

static gboolean
manual_block(
	gpointer                   data,
	const AxisWebManualTarget *target,
	gint64                     candidate_id,
	const gchar               *user,
	GError                   **error
){
	return axis_books_block_candidate(data, target->owner_id, candidate_id, user, error);
}

static AxisWebManualInfo manual_info = {
	"/books",
	"book",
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
	AXIS_BOOKS_MODULE_ID,
	NULL,	/* own: the format profile's words, set at registration */
	manual_more
};

/* ── Format profiles ────────────────────────────────────────────── */

typedef struct
{
	GPtrArray *profiles;
	GError    *error;
} ProfilesWork;

static void
profiles_work_free(gpointer data)
{
	ProfilesWork *work = data;

	g_clear_pointer(&work->profiles, g_ptr_array_unref);
	g_clear_error(&work->error);
	g_free(work);
}

static void
profiles_run(
	AxisBooks *self,
	gpointer   data
){
	ProfilesWork *work = data;

	(void)axis_books_profiles(self, &work->profiles, &work->error);
}

/* "EPUB, AZW3, MOBI". */
static gchar *
formats_text(gchar **formats)
{
	g_autoptr(GString) text = g_string_new(NULL);
	guint i;

	for (i = 0; formats != NULL && formats[i] != NULL; i++) {
		g_autofree gchar *upper = g_ascii_strup(formats[i], -1);

		g_string_append_printf(text, "%s%s", i > 0 ? ", " : "", upper);
	}
	return g_strdup(text->str);
}

static HtmxResponse *
profiles_done(
	AxisBooks   *self,
	HtmxRequest *request,
	gpointer     data
){
	static const AxisWebColumn columns[] = {
		{ "Name", AXIS_WEB_COL_NAME },
		{ "Formats, best first", AXIS_WEB_COL_TEXT },
		{ "A release that names no format", AXIS_WEB_COL_TEXT },
		{ "Languages", AXIS_WEB_COL_TEXT },
		{ "Largest", AXIS_WEB_COL_SIZE },
		{ "Books", AXIS_WEB_COL_COUNT },
		{ NULL, 0 }
	};
	ProfilesWork *work = data;
	g_autoptr(HtmxDiv) content = htmx_div_new();
	HtmxNode *table;
	HtmxTbody *body;
	guint i;

	if (work->error != NULL)
		return axis_web_internal_error(request, work->error);
	ADD(content, heading(1, "Format profiles"));
	ADD(content, axis_web_page_intro("A format profile says which releases of a book Axis takes, and which first: "
		"the formats in their order, then a retail release when the profile prefers one, then the kind of source "
		"preferred under Settings, the most seeders or the youngest post, and the newest. A pack of several books, "
		"a summary, a study guide and an audio release are never taken by a search. This version cannot change "
		"the profiles."));
	table = axis_web_table_new("book-profiles", columns);
	body = htmx_tbody_new();
	for (i = 0; i < work->profiles->len; i++) {
		const AxisBookProfile *profile = g_ptr_array_index(work->profiles, i);
		g_autofree gchar *formats = formats_text(profile->formats);
		g_autofree gchar *named = axis_region_languages_words((const gchar *const *)profile->languages, "and");
		/* Its own, or the installation's (add-region-rule). */
		g_autofree gchar *languages = profile->languages == NULL || profile->languages[0] == NULL ?
			g_strdup("Any (Region and language names none)") : profile->languages_follow ?
			g_strdup_printf("%s (follows Region and language)", named) : g_strdup(named);
		g_autofree gchar *size = axis_web_browser_format_size((guint64)profile->max_bytes);
		g_autofree gchar *count = g_strdup_printf("%" G_GINT64_FORMAT, profile->books);
		HtmxTr *row = htmx_tr_new();

		ADD(row, htmx_td_new_with_text(profile->name));
		ADD(row, htmx_td_new_with_text(formats));
		ADD(row, htmx_td_new_with_text(profile->unstated_ok ? "Taken, after the formats named" : "Refused"));
		ADD(row, htmx_td_new_with_text(languages));
		ADD(row, htmx_td_new_with_text(size));
		ADD(row, htmx_td_new_with_text(count));
		ADD(body, row);
	}
	ADD(table, body);
	ADD(content, table);
	return axis_web_page_respond(request, "Format profiles", HTMX_NODE(content));
}

static HtmxResponse *
handle_profiles(HtmxRequest *request, GHashTable *params, gpointer user_data)
{
	return axis_books_web_dispatch(user_data, request, profiles_run, profiles_done, g_new0(ProfilesWork, 1),
		profiles_work_free);
}

/* ── Book details ───────────────────────────────────────────────── */

typedef enum
{
	SIGNIN_SHOW,
	SIGNIN_START,
	SIGNIN_CANCEL,
	SIGNIN_OUT
} SigninAct;

/* What became of the provider's answers (AxisMetaProviderStatus). */
typedef struct
{
	gint64  unreadable_us;	/* the last one could not be read, then; 0: it could */
	gchar  *unreadable_why;	/* nullable: why, in short */
	guint   unreadable_runs;	/* how many in a row could not */
	gint64  readable_us;	/* the last one that could; 0: none since the start */
} Answers;

/* A notice that the provider's answers cannot be read only after this many
 * in a row: one answer of a shape Axis does not read, among answers that
 * are fine, is no notice. */
#define UNREADABLE_NOTICE_RUNS 3

/* The most characters of the reason a notice gives. */
#define UNREADABLE_NOTICE_CHARS 120

static void
answers_clear(Answers *answers)
{
	g_clear_pointer(&answers->unreadable_why, g_free);
	memset(answers, 0, sizeof(*answers));
}

static void
answers_get(
	AxisMeta                   *meta,
	const AxisMetaProviderInfo *info,
	Answers                    *answers
){
	guint i;

	memset(answers, 0, sizeof(*answers));
	for (i = 0; info != NULL && i < axis_meta_n_providers(meta); i++) {
		AxisMetaProviderStatus status;

		if (axis_meta_provider_at(meta, i) != info)
			continue;
		axis_meta_provider_status(meta, i, &status);
		answers->unreadable_us = status.unreadable_us;
		answers->unreadable_why = g_steal_pointer(&status.unreadable_why);
		answers->unreadable_runs = status.unreadable_runs;
		answers->readable_us = status.readable_us;
		axis_meta_provider_status_clear(&status);
	}
}

/* Whether the reason an answer could not be read says that Axis's question
 * no longer fits the provider: the one case a newer version of Axis is
 * needed for. */
static gboolean
answers_question_old(const Answers *answers)
{
	return answers->unreadable_why != NULL && g_str_has_prefix(answers->unreadable_why, AXIS_META_GRAPHQL_SCHEMA_WHY);
}

typedef struct
{
	SigninAct                   act;
	gboolean                    fragment;	/* the polled part only */
	const AxisMetaProviderInfo *provider;	/* the primary, now */
	const AxisMetaProviderInfo *hardcover;	/* nullable */
	AxisMetaSigninStatus        signin;
	Answers                     answers;
	gboolean                    contact;
	gboolean                    revoked;
	GError                     *error;
} DetailsWork;

static void
details_work_free(gpointer data)
{
	DetailsWork *work = data;

	axis_meta_signin_status_clear(&work->signin);
	answers_clear(&work->answers);
	g_clear_error(&work->error);
	g_free(work);
}

static void
details_run(
	AxisBooks *self,
	gpointer   data
){
	DetailsWork *work = data;
	AxisMeta *meta = axis_books_get_meta(self);

	work->hardcover = axis_books_signin_provider(self);
	switch (work->act) {
	case SIGNIN_START:
		if (work->hardcover != NULL)
			(void)axis_meta_signin_start(meta, work->hardcover->name, &work->error);
		return;
	case SIGNIN_CANCEL:
		if (work->hardcover != NULL)
			axis_meta_signin_cancel(meta, work->hardcover->name);
		return;
	case SIGNIN_OUT:
		if (work->hardcover != NULL)
			(void)axis_meta_signin_sign_out(meta, work->hardcover->name, &work->revoked, &work->error);
		return;
	case SIGNIN_SHOW:
		break;
	}
	work->provider = axis_books_provider(self);
	{
		g_autofree gchar *contact = axis_books_contact(self);

		work->contact = contact != NULL;
	}
	if (work->hardcover != NULL) {
		axis_meta_signin_get_status(meta, work->hardcover->name, &work->signin);
		answers_get(meta, work->hardcover, &work->answers);
	}
}

static HtmxNode *
signin_form(
	HtmxRequest *request,
	const gchar *action,
	const gchar *label,
	const gchar *css
){
	HtmxForm *form = post_form(request, action);

	htmx_element_add_class(HTMX_ELEMENT(form), "inline-form");
	ADD(form, submit_button(label, css));
	return HTMX_NODE(form);
}

/* The day's budget: "12 of 5000 used today, as Hardcover counts them; the
 * day renews at 14:00 UTC." */
static HtmxNode *
budget_line(const AxisMetaSigninStatus *signin)
{
	g_autofree gchar *when = axis_web_storage_format_time(signin->budget_reset_us, "");
	g_autofree gchar *text = g_strdup_printf("Questions to Hardcover today: %" G_GINT64_FORMAT " of %" G_GINT64_FORMAT
		" used, %s; the day's budget renews at %s.", signin->budget_used, signin->budget_limit,
		signin->budget_from_provider ? "as Hardcover counts them" : "as Axis counts them since midnight UTC",
		when);

	return axis_web_storage_text(NULL, text);
}

/* The sign-in while it waits for a person: polled (htmx, no script of this
 * page's own) until it ends, when the page is drawn again. */
static HtmxNode *
waiting_block(
	HtmxRequest                *request,
	const AxisMetaProviderInfo *hardcover,
	const AxisMetaSigninStatus *signin
){
	HtmxDiv *block = htmx_div_new();
	HtmxP *line = htmx_p_new();
	HtmxP *code = htmx_p_new();
	g_autofree gchar *expires = axis_web_storage_format_time(signin->expires_us, "");
	g_autofree gchar *until = g_strdup_printf("The code is good until %s. This part of the page follows the sign-in "
		"by itself; you can also reload the page.", expires);

	htmx_element_set_id(HTMX_ELEMENT(block), "hardcover-signin");
	htmx_element_set_attribute(HTMX_ELEMENT(block), "hx-get", "/books/details/sign-in");
	htmx_element_set_attribute(HTMX_ELEMENT(block), "hx-trigger", "every 3s");
	htmx_element_set_attribute(HTMX_ELEMENT(block), "hx-swap", "outerHTML");
	text_node(HTMX_NODE(line), NULL, "To sign Axis in, open ");
	ADD(line, axis_web_browser_link(signin->link, signin->link));
	{
		HtmxSpan *rest = htmx_span_new();

		htmx_node_set_text_content(HTMX_NODE(rest), ", sign in to Hardcover there if it asks, and enter this code:");
		ADD(line, rest);
	}
	ADD(block, line);
	htmx_element_add_class(HTMX_ELEMENT(code), "signin-code");
	ADD(code, htmx_code_new_with_text(signin->user_code));
	ADD(block, code);
	if (signin->link_complete != NULL) {
		HtmxP *direct = htmx_p_new();

		text_node(HTMX_NODE(direct), NULL, "Or open this address, which has the code in it: ");
		ADD(direct, axis_web_browser_link(signin->link_complete, signin->link_complete));
		ADD(block, direct);
	}
	ADD(block, axis_web_storage_text("help", until));
	ADD(block, signin_form(request, "/books/details/cancel", "Cancel the sign-in", NULL));
	(void)hardcover;
	return HTMX_NODE(block);
}

/* The Hardcover card's sign-in part (id hardcover-signin). */
static HtmxNode *
signin_block(
	HtmxRequest *request,
	DetailsWork *work
){
	const AxisMetaSigninStatus *signin = &work->signin;
	const AxisMetaProviderInfo *hardcover = work->hardcover;
	HtmxDiv *block;

	if (hardcover != NULL && signin->state == AXIS_META_SIGNIN_WAITING)
		return waiting_block(request, hardcover, signin);
	block = htmx_div_new();
	htmx_element_set_id(HTMX_ELEMENT(block), "hardcover-signin");
	switch (hardcover != NULL ? signin->state : AXIS_META_SIGNIN_UNAVAILABLE) {
	case AXIS_META_SIGNIN_SIGNED_IN: {
		g_autofree gchar *since = axis_web_storage_format_time(signin->signed_in_us, "");
		g_autofree gchar *text = signin->signed_in_us != 0 ?
			g_strdup_printf("Axis is signed in to Hardcover since %s.", since) :
			g_strdup("Axis is signed in to Hardcover.");

		ADD(block, axis_web_storage_text(NULL, text));
		ADD(block, axis_web_storage_text("help", "Hardcover does not tell Axis whose account it is signed in "
			"with: that needs more access than Axis asks for. Axis reads Hardcover's catalogue only "
			"(read:catalog), and nothing of the account."));
		ADD(block, budget_line(signin));
		ADD(block, signin_form(request, "/books/details/sign-out", "Sign out of Hardcover", "button-danger"));
		ADD(block, axis_web_storage_text("help", "Signing out revokes Axis's access at Hardcover and forgets it "
			"here. Open Library then gives the details of books."));
		return HTMX_NODE(block);
	}
	case AXIS_META_SIGNIN_REFUSED:
	case AXIS_META_SIGNIN_LOST: {
		g_autofree gchar *when = axis_web_storage_format_time(signin->ended_us, "");
		g_autofree gchar *text = signin->state == AXIS_META_SIGNIN_REFUSED ?
			g_strdup_printf("Hardcover refused Axis's sign-in on %s: nothing is sent to Hardcover until you sign "
				"in again. Open Library gives the details of books meanwhile.", when) :
			g_strdup_printf("Axis's sign-in to Hardcover was lost on %s: the answer to a renewal of the sign-in did "
				"not arrive, so it may have been used up, and Axis does not use it again. Sign in again. Open "
				"Library gives the details of books meanwhile.", when);
		HtmxP *tidy = htmx_p_new();

		ADD(block, axis_web_browser_warning(text));
		if (signin->problem != NULL)
			ADD(block, axis_web_browser_warning(signin->problem));
		htmx_element_add_class(HTMX_ELEMENT(tidy), "help");
		text_node(HTMX_NODE(tidy), NULL, "Hardcover lists the applications you approved, where you can remove the "
			"old one: ");
		ADD(tidy, axis_web_browser_link(hardcover->signin->account_url, hardcover->signin->account_url));
		ADD(block, tidy);
		ADD(block, signin_form(request, "/books/details/sign-in", "Sign in to Hardcover", "button-primary"));
		return HTMX_NODE(block);
	}
	case AXIS_META_SIGNIN_SIGNED_OUT:
		ADD(block, axis_web_storage_text(NULL, "Axis is not signed in to Hardcover. Open Library gives the details "
			"and covers of books."));
		if (signin->problem != NULL)
			ADD(block, axis_web_browser_warning(signin->problem));
		ADD(block, axis_web_storage_text("help", "Hardcover knows series and their order, which Open Library does "
			"not always know. To sign in, Axis shows a code here, and you enter it at Hardcover and approve Axis. "
			"Axis asks to read Hardcover's catalogue only (read:catalog), and nothing of your account; it keeps "
			"what Hardcover gives it as secrets, never shown on any page."));
		ADD(block, signin_form(request, "/books/details/sign-in", "Sign in to Hardcover", "button-primary"));
		return HTMX_NODE(block);
	default:
		ADD(block, axis_web_storage_text(NULL, "Hardcover sign-in is not available: this build of Axis has no "
			"Hardcover client id, and none is set in Settings. Open Library gives the details and covers of "
			"books."));
		return HTMX_NODE(block);
	}
}

/* What the Hardcover card says of its answers: when the last one Axis
 * could read came, and when the last one could not be read, when and why. */
static HtmxNode *
answers_block(const Answers *answers)
{
	g_autoptr(HtmxDiv) block = htmx_div_new();
	g_autofree gchar *last = NULL;

	if (answers->readable_us != 0) {
		g_autofree gchar *when = axis_web_storage_format_time(answers->readable_us, "");

		last = g_strdup_printf("Hardcover last gave an answer that Axis could read on %s.", when);
	} else {
		last = g_strdup("Hardcover has not given an answer that Axis could read since Axis last started.");
	}
	ADD(block, axis_web_storage_text(NULL, last));
	if (answers->unreadable_us != 0) {
		g_autofree gchar *when = axis_web_storage_format_time(answers->unreadable_us, "");
		g_autoptr(GString) text = g_string_new(NULL);

		g_string_append_printf(text, "Axis could not read Hardcover's last answer, on %s: %s. Axis kept nothing of "
			"it, and shows the details that it stored before.", when, answers->unreadable_why != NULL ?
			answers->unreadable_why : "it was not of the shape that Axis reads");
		if (answers->unreadable_runs >= UNREADABLE_NOTICE_RUNS)
			g_string_append_printf(text, " That is %u answers in a row.", answers->unreadable_runs);
		else
			g_string_append_printf(text, " That is %s in a row, so it is not a notice yet: the answers after it may "
				"be fine.", answers->unreadable_runs == 2 ? "two answers" : "one answer");
		if (answers_question_old(answers))
			g_string_append(text, " A newer version of Axis may be needed.");
		ADD(block, axis_web_browser_warning(text->str));
	}
	return HTMX_NODE(g_steal_pointer(&block));
}

static HtmxResponse *
details_page(
	AxisBooks   *self,
	HtmxRequest *request,
	DetailsWork *work
){
	g_autoptr(HtmxDiv) content = htmx_div_new();
	const gchar *done = htmx_request_get_query_param(request, "done");
	g_autofree gchar *primary = NULL;
	HtmxNode *card;

	ADD(content, heading(1, "Book details"));
	ADD(content, axis_web_page_intro("Where Axis gets the details of books: titles, authors, series, editions and "
		"covers."));
	if (g_strcmp0(done, "signed-out") == 0)
		ADD(content, axis_web_storage_text("notice notice-ok", "Signed out: Hardcover revoked Axis's access, and "
			"Axis forgot it."));
	else if (g_strcmp0(done, "signed-out-here") == 0)
		ADD(content, axis_web_storage_text("notice notice-warning", "Signed out here: Axis forgot its access, but "
			"Hardcover did not confirm that it revoked it. Remove Axis from the applications you approved at "
			"Hardcover."));

	card = card_new("Primary provider for books");
	if (work->provider == NULL)
		primary = g_strdup("No books provider can answer now.");
	else if (work->provider->signin != NULL)
		primary = g_strdup_printf("%s gives the details and covers of books. Open Library gives the cover of a "
			"book that %s has none for, and answers when %s does not.", work->provider->label, work->provider->label,
			work->provider->label);
	else
		primary = g_strdup_printf("%s gives the details and covers of books.", work->provider->label);
	ADD(card, axis_web_storage_text(NULL, primary));
	if (work->provider != NULL)
		ADD(card, axis_web_meta_attribution(work->provider));
	ADD(content, card);

	card = card_new("Hardcover");
	htmx_element_set_id(HTMX_ELEMENT(card), "hardcover");
	ADD(card, answers_block(&work->answers));
	ADD(card, signin_block(request, work));
	ADD(content, card);

	card = card_new("Open Library");
	htmx_element_set_id(HTMX_ELEMENT(card), "openlibrary");
	ADD(card, axis_web_storage_text(NULL, work->contact ? "A contact address is set: Axis sends it with each "
		"request to Open Library and asks up to three times a second." : "No contact address is set: Axis asks "
		"Open Library at most once a second. Open Library asks applications to give one, and then allows three "
		"requests a second."));
	ADD(card, axis_web_browser_link("/admin/settings#module-books", "Set the contact address in Settings"));
	ADD(content, card);
	(void)self;
	return axis_web_page_respond(request, "Book details", HTMX_NODE(content));
}

static HtmxResponse *
details_done(
	AxisBooks   *self,
	HtmxRequest *request,
	gpointer     data
){
	DetailsWork *work = data;

	switch (work->act) {
	case SIGNIN_START:
		if (work->error != NULL) {
			if (work->error->domain != AXIS_META_ERROR)
				return axis_web_internal_error(request, work->error);
			return axis_web_error_respond(request, work->error->code == AXIS_META_ERROR_INVALID ? 409 : 502,
				"Not signed in", work->error->message);
		}
		axis_web_storage_audit(request, "a sign-in to Hardcover started");
		return axis_web_place_redirect(request, "/books/details", NULL, "hardcover");
	case SIGNIN_CANCEL:
		return axis_web_place_redirect(request, "/books/details", NULL, "hardcover");
	case SIGNIN_OUT:
		if (work->error != NULL)
			return axis_web_internal_error(request, work->error);
		axis_web_storage_audit(request, "signed Axis out of Hardcover%s", work->revoked ? "" :
			" (Hardcover did not confirm the revocation)");
		return axis_web_place_redirect(request, "/books/details", work->revoked ? "signed-out" : "signed-out-here",
			"hardcover");
	case SIGNIN_SHOW:
		break;
	}
	if (work->fragment) {
		HtmxNode *block = signin_block(request, work);
		HtmxResponse *response = htmx_response_new();
		g_autofree gchar *markup = htmx_element_render(HTMX_ELEMENT(block));

		htmx_response_set_content(response, markup);
		htmx_response_set_content_type(response, "text/html; charset=utf-8");
		htmx_response_add_header(response, "Vary", "HX-Request, HX-History-Restore-Request");
		/* The sign-in ended: the page is drawn again, with how. */
		if (work->signin.state != AXIS_META_SIGNIN_WAITING)
			htmx_response_add_header(response, "HX-Refresh", "true");
		g_object_unref(block);
		return response;
	}
	return details_page(self, request, work);
}

static HtmxResponse *
start_details(
	HtmxRequest *request,
	gpointer     user_data,
	SigninAct    act,
	gboolean     fragment
){
	DetailsWork *work = g_new0(DetailsWork, 1);

	work->act = act;
	work->fragment = fragment;
	return axis_books_web_dispatch(user_data, request, details_run, details_done, work, details_work_free);
}

static HtmxResponse *
handle_details(HtmxRequest *request, GHashTable *params, gpointer user_data)
{
	return start_details(request, user_data, SIGNIN_SHOW, FALSE);
}

static HtmxResponse *
handle_signin_status(HtmxRequest *request, GHashTable *params, gpointer user_data)
{
	return start_details(request, user_data, SIGNIN_SHOW, TRUE);
}

static HtmxResponse *
handle_signin_start(HtmxRequest *request, GHashTable *params, gpointer user_data)
{
	return start_details(request, user_data, SIGNIN_START, FALSE);
}

static HtmxResponse *
handle_signin_cancel(HtmxRequest *request, GHashTable *params, gpointer user_data)
{
	return start_details(request, user_data, SIGNIN_CANCEL, FALSE);
}

static HtmxResponse *
handle_signin_out(HtmxRequest *request, GHashTable *params, gpointer user_data)
{
	return start_details(request, user_data, SIGNIN_OUT, FALSE);
}

/* ── Notices ────────────────────────────────────────────────────── */

/* The books that need attention, at most. */
#define ATTENTION_BOOKS 100

/*
 * (Stage 2.)  A book whose file waits in an ingest folder past
 * books.handover_wait, not taken: one notice for each, "Waiting for you",
 * naming the book and linking to its page, where "Take it back" is.
 * "newest" is the hand-over's id, so that another hand-over of the book not
 * taken is a new occurrence.
 */
static gboolean
handover_source(
	AxisBooks                   *self,
	const AxisAttentionReading  *reading,
	GPtrArray                   *items,
	GError                     **error
){
	g_autoptr(AxisDbResult) result = NULL;
	guint i;

	if (!axis_db_pool_query_bounded(self->pool,
	        "SELECT b.id, t.title, (SELECT a.name FROM meta_book_credit c JOIN meta_book_author a ON a.id = c.author_id"
	        "  WHERE c.title_id = t.id AND c.role = 'author' ORDER BY c.position LIMIT 1),"
	        " h.id, h.folder_name, h.name, (extract(epoch FROM h.handed_at) * 1000000)::bigint"
	        " FROM book_handover h JOIN book b ON b.id = h.book_id JOIN meta_title t ON t.id = b.title_id"
	        " WHERE h.state = 'not_taken' ORDER BY h.id LIMIT " G_STRINGIFY(ATTENTION_BOOKS), reading->deadline_ms,
	        &result, error))
		return FALSE;
	for (i = 0; i < axis_db_result_get_n_rows(result); i++) {
		const gchar *title = axis_db_result_get_text(result, i, 1);
		const gchar *author = axis_db_result_get_text(result, i, 2);
		g_autofree gchar *name = author != NULL ? g_strdup_printf("%s by %s", title, author) : g_strdup(title);
		g_autofree gchar *shown = axis_library_name_display(axis_db_result_get_text(result, i, 5));
		g_autofree gchar *subject = NULL;
		g_autofree gchar *href = NULL;
		g_autofree gchar *tail = NULL;
		AxisAttentionItem *item;
		gint64 book = 0;
		gint64 handover = 0;
		gint64 since = 0;

		axis_db_result_get_int64(result, i, 0, &book);
		axis_db_result_get_int64(result, i, 3, &handover);
		axis_db_result_get_int64(result, i, 6, &since);
		subject = g_strdup_printf("%" G_GINT64_FORMAT, book);
		href = g_strdup_printf("/books/%" G_GINT64_FORMAT, book);
		tail = g_strdup_printf(" was handed to the ingest folder %s as %s, and the library application has not taken "
			"it. Check that it watches that folder and may delete files in it, or take the file back.",
			axis_db_result_get_text(result, i, 4), shown);
		item = axis_attention_item_new("books.handover", subject, AXIS_ATTENTION_WAITING, 1, handover);
		axis_attention_item_say(item, "The file of ", name, tail);
		axis_attention_item_link(item, href, "Open the book");
		item->since_us = since;
		g_ptr_array_add(items, item);
	}
	return TRUE;
}

/*
 * The books that need a person, for "Needs attention" (stage 1c, task 3.4):
 * a book whose import is blocked (what its file says is another book, a file
 * locked by DRM or that Axis cannot read, a name that is taken, a pack), and
 * a monitored book with no file and nothing in flight that searches stopped
 * finding anything for (book.attention).  One notice for each book, "Waiting
 * for you", naming it and linking to its page, where the import's link and
 * the reason are (never to the Books list).  "newest" is the blocked
 * import's id, so that another blocked import of the book is a new
 * occurrence.  One statement over the books, each book's blocked import
 * found through the index import_open_owner.
 */
static gboolean
books_source(
	const AxisAttentionReading  *reading,
	GPtrArray                   *items,
	gpointer                     user_data,
	GError                     **error
){
	AxisBooks *self = user_data;
	g_autoptr(AxisDbResult) result = NULL;
	guint i;

	if (self->pool == NULL)
		return TRUE;
	if (!axis_db_pool_query_bounded(self->pool,
	        "SELECT b.id, t.title, (SELECT a.name FROM meta_book_credit c JOIN meta_book_author a ON a.id = c.author_id"
	        "  WHERE c.title_id = t.id AND c.role = 'author' ORDER BY c.position LIMIT 1),"
	        " coalesce(i.id, 0), i.release_name, i.reason_text, b.attention,"
	        " (extract(epoch FROM coalesce(i.updated_at, b.updated_at)) * 1000000)::bigint"
	        " FROM book b JOIN meta_title t ON t.id = b.title_id"
	        " LEFT JOIN LATERAL (SELECT x.id, x.release_name, x.reason_text, x.updated_at FROM import x"
	        "  WHERE x.module = '" AXIS_BOOKS_MODULE_ID "' AND x.owner_id = b.id AND x.state = 'blocked'"
	        "  ORDER BY x.id DESC LIMIT 1) i ON true"
	        " WHERE i.id IS NOT NULL OR (b.attention IS NOT NULL AND b.monitored"
	        "  AND NOT EXISTS (SELECT 1 FROM book_grab g WHERE g.book_id = b.id AND g.closed_at IS NULL)"
	        "  AND NOT EXISTS (SELECT 1 FROM book_file f JOIN library_file lf ON lf.id = f.file_id"
	        "   WHERE f.book_id = b.id AND lf.state = 'present')"
	        "  AND NOT EXISTS (SELECT 1 FROM book_handover h WHERE h.book_id = b.id"
	        "   AND h.state IN ('handed', 'not_taken', 'taken'))"
	        "  AND NOT " AXIS_BOOKS_IN_CALIBRE_SQL("b") ")"
	        " ORDER BY b.id LIMIT " G_STRINGIFY(ATTENTION_BOOKS), reading->deadline_ms, &result, error))
		return FALSE;
	if (!handover_source(self, reading, items, error) ||
	    /* The EPUB copies: a book's third strike, and the converter's faults. */
	    !axis_books_convert_attention(self, reading, items, error) ||
	    /* The files of the import folders that wait for a person (stage 3). */
	    !axis_books_import_folder_attention(self, reading, items, error) ||
	    !axis_books_follows_attention(self, reading, items, error) ||
	    /* The direct sources that refuse, or are not themselves (stage 6). */
	    !axis_books_sources_attention(self, reading, items, error) ||
	    !axis_books_irc_attention(self, reading, items, error))
		return FALSE;
	for (i = 0; i < axis_db_result_get_n_rows(result); i++) {
		const gchar *title = axis_db_result_get_text(result, i, 1);
		const gchar *author = axis_db_result_get_text(result, i, 2);
		const gchar *release = axis_db_result_get_text(result, i, 4);
		const gchar *why = axis_db_result_get_text(result, i, 5);
		const gchar *attention = axis_db_result_get_text(result, i, 6);
		g_autofree gchar *subject = NULL;
		g_autofree gchar *href = NULL;
		g_autofree gchar *name = author != NULL ? g_strdup_printf("%s by %s", title, author) : g_strdup(title);
		g_autofree gchar *tail = NULL;
		AxisAttentionItem *item;
		gint64 book = 0;
		gint64 import = 0;
		gint64 since = 0;

		axis_db_result_get_int64(result, i, 0, &book);
		axis_db_result_get_int64(result, i, 3, &import);
		axis_db_result_get_int64(result, i, 7, &since);
		subject = g_strdup_printf("%" G_GINT64_FORMAT, book);
		href = g_strdup_printf("/books/%" G_GINT64_FORMAT, book);
		if (import != 0)
			tail = g_strdup_printf(": the import of %s is blocked. %s", release != NULL ? release : "its download",
				why != NULL ? why : "A person must decide what to do with its file.");
		else
			tail = g_strdup_printf(" needs attention: %s", attention);
		item = axis_attention_item_new("books.attention", subject, AXIS_ATTENTION_WAITING, 1, import);
		axis_attention_item_say(item, "The book ", name, tail);
		axis_attention_item_link(item, href, "Open the book");
		item->since_us = since;
		g_ptr_array_add(items, item);
	}
	return TRUE;
}

/* The book converter's card on Helper programs. */
static HtmxNode *
books_helpers_card(gpointer user_data)
{
	return axis_books_convert_helpers_card(user_data);
}

/*
 * The sign-in to Hardcover, for "Needs attention", while the Books module is
 * on: refused or lost (only a person signs in again: "Waiting for you"), and
 * its answers that cannot be read ("Worth a look").  Each links to the Book
 * details page, where it is dealt with.  One small statement (how the
 * sign-in ended, as stored); the rest is in memory, and nothing waits for a
 * renewal of the sign-in.
 */
static gboolean
signin_source(
	const AxisAttentionReading  *reading,
	GPtrArray                   *items,
	gpointer                     user_data,
	GError                     **error
){
	AxisBooks *self = user_data;
	const AxisMetaProviderInfo *hardcover = axis_books_signin_provider(self);
	g_autoptr(AxisDbResult) result = NULL;
	AxisAttentionItem *item;
	const gchar *params[1];
	Answers answers;

	if (hardcover == NULL)
		return TRUE;
	params[0] = hardcover->name;
	if (self->pool != NULL &&
	    !axis_db_pool_exec(self->pool, "SELECT ended_why, (extract(epoch FROM ended_at) * 1000000)::bigint"
	        " FROM meta_signin WHERE provider = $1 AND ended_why IS NOT NULL", 1, params, &result, error))
		return FALSE;
	if (result != NULL && axis_db_result_get_n_rows(result) > 0) {
		gboolean refused = g_strcmp0(axis_db_result_get_text(result, 0, 0), "refused") == 0;
		gint64 ended = 0;

		axis_db_result_get_int64(result, 0, 1, &ended);
		item = axis_attention_item_new("books.signin", hardcover->name, AXIS_ATTENTION_WAITING, 1,
			ended / G_USEC_PER_SEC);
		axis_attention_item_say(item, refused ?
			"Hardcover refused Axis's sign-in: sign in to Hardcover again. Open Library gives the details of books "
			"meanwhile." :
			"Axis's sign-in to Hardcover was lost: sign in to Hardcover again. Open Library gives the details of "
			"books meanwhile.", NULL, NULL);
		axis_attention_item_link(item, "/books/details#hardcover", "Open Book details");
		item->since_us = ended;
		g_ptr_array_add(items, item);
	}
	answers_get(axis_books_get_meta(self), hardcover, &answers);
	/* Only after answers in a row that could not be read, with none that
	 * could between; one that can be read clears it. */
	if (answers.unreadable_us != 0 && answers.unreadable_runs >= UNREADABLE_NOTICE_RUNS) {
		g_autofree gchar *why = axis_library_text_clean(answers.unreadable_why != NULL ? answers.unreadable_why :
			"it was not of the shape that Axis reads", UNREADABLE_NOTICE_CHARS);
		g_autofree gchar *text = g_strdup_printf("Hardcover's answers cannot be read: %s. The details stored "
			"before are shown.%s", why, answers_question_old(&answers) ? " A newer version of Axis may be needed." :
			"");

		item = axis_attention_item_new("books.unreadable", hardcover->name, AXIS_ATTENTION_LOOK, 1,
			answers.unreadable_us / G_USEC_PER_SEC);
		axis_attention_item_say(item, text, NULL, NULL);
		axis_attention_item_link(item, "/books/details#hardcover", "Open Book details");
		item->since_us = answers.unreadable_us;
		g_ptr_array_add(items, item);
	}
	answers_clear(&answers);
	(void)reading;
	return TRUE;
}

/* ── A book's card and title page elsewhere ─────────────────────── */

/* The state of a book on a card that opens its page, or beside the button
 * that does: a label. */
static HtmxNode *
state_mark(const AxisBookFacts *book)
{
	AxisBookState state = axis_book_derive(book, NULL);
	g_autofree gchar *css = g_strdup_printf("film-mark-%s", axis_book_state_name(state));
	HtmxNode *mark = text_node(HTMX_NODE(htmx_span_new()), "film-mark", axis_book_state_label(state));

	htmx_element_add_class(HTMX_ELEMENT(mark), css);
	return mark;
}

/* Whether the person has it: in a folder Axis keeps, in a Calibre library
 * that Axis reads, or handed over to the library application. */
static gboolean
book_had(const AxisBookFacts *book)
{
	AxisBookState state = axis_book_derive(book, NULL);

	return book->has_file || state == AXIS_BOOK_IN_LIBRARY || state == AXIS_BOOK_HANDED_OVER;
}

/* The books of the titles shown: title id -> AxisBookFacts. */
static gpointer
actions_collect(
	const GPtrArray    *titles,
	AxisWebActionPlace  place,
	gpointer            user_data
){
	AxisBooks *self = user_data;
	g_autoptr(GArray) ids = g_array_new(FALSE, FALSE, sizeof(gint64));
	g_autoptr(GError) error = NULL;
	GHashTable *books = NULL;
	guint i;

	for (i = 0; titles != NULL && i < titles->len; i++) {
		const AxisMetaTitle *title = g_ptr_array_index(titles, i);

		if (title->kind == AXIS_META_KIND_BOOK && title->id > 0)
			g_array_append_val(ids, title->id);
	}
	if (ids->len == 0)
		return NULL;
	if (!axis_books_find_titles(self, ids, &books, &error)) {
		g_debug("books: the cards' books could not be read: %s", error->message);
		return NULL;
	}
	return books;
}

static HtmxNode *
actions_render(
	HtmxRequest         *request,
	AxisWebActionPlace   place,
	const AxisMetaTitle *title,
	gpointer             figures,
	gpointer             user_data
){
	GHashTable *books = figures;
	const AxisBookFacts *book;

	if (books == NULL || title->kind != AXIS_META_KIND_BOOK || title->id <= 0 ||
	    (place != AXIS_WEB_ACTION_CARD && place != AXIS_WEB_ACTION_PAGE))
		return NULL;
	book = g_hash_table_lookup(books, &title->id);
	if (book != NULL) {
		g_autofree gchar *page = book_href(book->id);

		/* (On a card the whole card opens the book's page.) */
		return place == AXIS_WEB_ACTION_CARD ? state_mark(book) : axis_web_library_piece_new(request,
			state_mark(book), page, book_had(book), "Books");
	}
	if (!axis_web_request_is_admin(request))
		return NULL;
	{
		HtmxForm *form = post_form(request, "/books");
		g_autofree gchar *value = g_strdup_printf("%" G_GINT64_FORMAT, title->id);
		g_autofree gchar *aria = g_strdup_printf("Add %s to Books", title->title);
		HtmxNode *button = submit_button("Add to Books", "button-small");

		htmx_element_add_class(HTMX_ELEMENT(form), "film-button");
		ADD(form, hidden("title", value));
		htmx_element_set_attribute(HTMX_ELEMENT(button), "aria-label", aria);
		ADD(form, button);
		return HTMX_NODE(form);
	}
}

static gboolean
actions_library(
	const AxisMetaTitle  *title,
	gpointer              figures,
	gchar               **page,
	gpointer              user_data
){
	const AxisBookFacts *book = figures != NULL && title->kind == AXIS_META_KIND_BOOK ?
		g_hash_table_lookup(figures, &title->id) : NULL;

	if (book == NULL)
		return FALSE;
	*page = book_href(book->id);
	return book_had(book);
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
	return axis_books_find_held(user_data, words, most, ids, error);
}

static void
actions_free(gpointer figures)
{
	if (figures != NULL)
		g_hash_table_unref(figures);
}

/* ── The dashboard ──────────────────────────────────────────────── */

typedef struct
{
	gboolean ok;
	guint    counts[AXIS_BOOK_N_STATES];
	gint64   taken_us;
} DashFigures;

static gpointer
dash_collect(gpointer user_data)
{
	AxisBooks *self = user_data;
	DashFigures *figures = g_new0(DashFigures, 1);
	g_autoptr(GError) error = NULL;

	figures->taken_us = g_get_real_time();
	figures->ok = axis_books_count(self, figures->counts, &error);
	if (!figures->ok)
		g_debug("dashboard: the books could not be counted: %s", error->message);
	return figures;
}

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
	guint total;
	guint i;

	if (figures == NULL || !figures->ok)
		return;
	total = 0;
	for (i = 0; i < AXIS_BOOK_N_STATES; i++)
		total += figures->counts[i];
	if (total == 0)
		return;
	piece = htmx_div_new();
	htmx_element_add_class(HTMX_ELEMENT(piece), "dash-piece");
	ADD(piece, text_node(HTMX_NODE(htmx_p_new()), "dash-subhead", "Books"));
	list = htmx_ul_new();
	htmx_element_add_class(HTMX_ELEMENT(list), "space-list");
	for (i = 0; i < AXIS_BOOK_N_STATES; i++) {
		g_autofree gchar *href = NULL;
		g_autofree gchar *count = NULL;
		HtmxLi *item;
		HtmxSpan *name;
		HtmxA *link;

		if (figures->counts[i] == 0)
			continue;
		href = g_strdup_printf("/books?state=%s", axis_book_state_name(i));
		count = g_strdup_printf("%u", figures->counts[i]);
		item = htmx_li_new();
		name = htmx_span_new();
		link = htmx_a_new_with_href(href);
		htmx_element_add_class(HTMX_ELEMENT(item), "space-item");
		htmx_element_add_class(HTMX_ELEMENT(name), "space-name");
		htmx_node_set_text_content(HTMX_NODE(link), axis_book_state_label(i));
		ADD(name, link);
		ADD(item, name);
		ADD(item, text_node(HTMX_NODE(htmx_span_new()), "space-figures", count));
		ADD(list, item);
	}
	ADD(piece, list);
	ADD(piece, axis_web_dashboard_as_of("As of", figures->taken_us));
	axis_web_dashboard_add(board, AXIS_WEB_DASHBOARD_COMING_IN, 30, "/books", HTMX_NODE(piece));
}

/* ── The routes ─────────────────────────────────────────────────── */

void
axis_books_web_register(
	AxisBooks *self,
	AxisWeb   *web
){
	axis_web_add_title_actions_full(web, actions_collect, actions_render, actions_library, actions_free, self);
	axis_web_add_title_finder(web, AXIS_META_KIND_BOOK, find_held, self);
	axis_web_add_attention_source(web, "the books provider's sign-in", signin_source, self);
	axis_web_add_attention_source(web, "the books", books_source, self);
	axis_web_add_helper_card(web, books_helpers_card, self);
	axis_web_add_dashboard_part(web, dash_collect, dash_render, g_free, self);
	/* The fixed addresses before the one with a parameter in its place. */
	axis_books_read_register(self, web);
	axis_books_import_folder_register(self, web);
	axis_books_calibre_register(self, web);
	axis_books_duplicates_register(self, web);
	axis_books_follows_register(self, web);
	axis_books_irc_register(self, web);
	axis_books_sources_register(self, web);
	axis_books_mail_register(self, web);
	axis_web_route_full(web, HTMX_METHOD_GET, "/books", AXIS_WEB_ROUTE_DEFAULT, handle_list, self);
	axis_web_route_full(web, HTMX_METHOD_GET, "/books/wanted", AXIS_WEB_ROUTE_DEFAULT, handle_wanted, self);
	axis_web_route_full(web, HTMX_METHOD_GET, "/books/history", AXIS_WEB_ROUTE_DEFAULT, handle_history, self);
	axis_web_route_full(web, HTMX_METHOD_GET, "/books/add", AXIS_WEB_ROUTE_ADMIN, handle_add_page, self);
	axis_web_route_full(web, HTMX_METHOD_GET, "/books/profiles", AXIS_WEB_ROUTE_ADMIN, handle_profiles, self);
	axis_web_route_full(web, HTMX_METHOD_GET, "/books/details", AXIS_WEB_ROUTE_ADMIN, handle_details, self);
	axis_web_route_full(web, HTMX_METHOD_GET, "/books/details/sign-in", AXIS_WEB_ROUTE_ADMIN, handle_signin_status,
		self);
	axis_web_route_full(web, HTMX_METHOD_POST, "/books/details/sign-in", AXIS_WEB_ROUTE_ADMIN, handle_signin_start,
		self);
	axis_web_route_full(web, HTMX_METHOD_POST, "/books/details/cancel", AXIS_WEB_ROUTE_ADMIN, handle_signin_cancel,
		self);
	axis_web_route_full(web, HTMX_METHOD_POST, "/books/details/sign-out", AXIS_WEB_ROUTE_ADMIN, handle_signin_out,
		self);
	axis_web_route_full(web, HTMX_METHOD_GET, "/books/:id", AXIS_WEB_ROUTE_DEFAULT, handle_book, self);
	axis_web_route_full(web, HTMX_METHOD_POST, "/books", AXIS_WEB_ROUTE_ADMIN, handle_add, self);
	axis_web_route_full(web, HTMX_METHOD_POST, "/books/:id/edit", AXIS_WEB_ROUTE_ADMIN, handle_edit, self);
	axis_web_route_full(web, HTMX_METHOD_POST, "/books/:id/remove", AXIS_WEB_ROUTE_ADMIN, handle_remove, self);
	axis_web_route_full(web, HTMX_METHOD_POST, "/books/:id/search", AXIS_WEB_ROUTE_ADMIN, handle_search, self);
	axis_web_route_full(web, HTMX_METHOD_POST, "/books/:id/take-back", AXIS_WEB_ROUTE_ADMIN, handle_take_back, self);
	axis_web_route_full(web, HTMX_METHOD_POST, "/books/:id/convert", AXIS_WEB_ROUTE_ADMIN, handle_convert, self);
	axis_web_route_full(web, HTMX_METHOD_POST, "/books/:id/blocklist/:entry/remove", AXIS_WEB_ROUTE_ADMIN,
		handle_unblock, self);
	/* The manual search, its grab by hand and by force (/books/:id/manual/...). */
	manual_info.own = axis_books_judge();
	axis_web_manual_register(web, &manual_info, self);
}
