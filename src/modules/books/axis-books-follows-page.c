/*
 * axis-books-follows-page.c - the Series and Authors pages of Books, and
 * the forms that follow a series or an author
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * (add-books-module, stages 4 and 5, design.md section 8, tasks 6.2 and
 * 7.1.)  /books/series and /books/authors list the follows of their kind,
 * each with its books and their states, and what each left out and why
 * (the first AXIS_BOOKS_FOLLOWS_SHOWN; the others by name, each linking to
 * its own page); then the series (or authors) of the books Axis manages
 * that no follow follows, with "Follow this series" ("Follow this author").
 * Each follow has a page of its own, /books/follows/<id>, where its notice,
 * its books' pages and the answers of its forms link.  Following, reading a
 * follow again and ending one are an administrator's, as adding a book is:
 *
 *   GET  /books/follows/<id>                the follow's own page
 *   GET  /books/series/follow?series=<id>   the form: profile, folder,
 *                                           "Only main books"
 *   POST /books/series/follow
 *   GET  /books/authors/follow?author=<id>  the form: profile, folder,
 *                                           "Only new books" or "All books"
 *   POST /books/authors/follow              "Only new books" follows; "All
 *                                           books" answers the list of the
 *                                           author's works first (a page,
 *                                           nothing added), whose form posts
 *                                           here again with reviewed=yes and
 *                                           the works left ticked
 *   POST /books/follows/<id>/refresh        "Read it again now"
 *   POST /books/follows/<id>/remove         "Stop following", and "Also
 *                                           remove the books it added that
 *                                           have no file"
 *
 * No script: every step is a form.
 */

#include "modules/books/axis-books-follows.h"
#include "modules/books/axis-books-mail.h"

#include <string.h>

#include "meta/axis-meta-hardcover-parse.h"
#include "modules/books/axis-books-private.h"
#include "web/axis-web-browser-private.h"
#include "web/axis-web-place.h"
#include "web/axis-web-private.h"
#include "web/axis-web-storage-private.h"
#include "web/axis-web-table.h"

#define ADD axis_web_storage_add

/* The works a review's answer may name, at most. */
#define MAX_PICKS 1000

#define PICK   "pick_"
#define LISTED "listed_"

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

static HtmxNode *
hidden_int(
	const gchar *name,
	gint64       value
){
	g_autofree gchar *text = g_strdup_printf("%" G_GINT64_FORMAT, value);

	return hidden(name, text);
}

/* Words with a link inside: one line. */
static HtmxNode *
line_with_link(
	const gchar *css,
	const gchar *before,
	const gchar *href,
	const gchar *label,
	const gchar *after
){
	HtmxP *line = htmx_p_new();

	if (css != NULL)
		htmx_element_add_class(HTMX_ELEMENT(line), css);
	if (before != NULL)
		ADD(line, span_text(before));
	ADD(line, axis_web_browser_link(href, label));
	if (after != NULL)
		ADD(line, span_text(after));
	return HTMX_NODE(line);
}

static const gchar *
path_of(AxisBooksFollowKind kind)
{
	return kind == AXIS_BOOKS_FOLLOW_SERIES ? AXIS_BOOKS_SERIES_PATH : AXIS_BOOKS_AUTHORS_PATH;
}

static const gchar *
page_label(AxisBooksFollowKind kind)
{
	return kind == AXIS_BOOKS_FOLLOW_SERIES ? "Open the Series page" : "Open the Authors page";
}

/* The follow's own page. */
static gchar *
follow_href(gint64 id)
{
	return g_strdup_printf(AXIS_BOOKS_FOLLOW_PATH "/%" G_GINT64_FORMAT, id);
}

/* A select of the profiles, @chosen marked (0: the first). */
static HtmxNode *
profile_field(
	const GPtrArray *profiles,
	gint64           chosen
){
	HtmxDiv *field = htmx_div_new();
	HtmxLabel *label = htmx_label_new_for("follow-profile");
	HtmxSelect *select = htmx_select_new_with_name("profile");
	guint i;

	htmx_element_add_class(HTMX_ELEMENT(field), "field");
	htmx_node_set_text_content(HTMX_NODE(label), "Format profile of the books it adds");
	ADD(field, label);
	htmx_element_set_id(HTMX_ELEMENT(select), "follow-profile");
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

/* A select of the library folders for Books: the only one chosen when
 * there is one, else None yet. */
static HtmxNode *
folder_field(
	const GPtrArray *folders,
	gint64           chosen
){
	HtmxDiv *field = htmx_div_new();
	HtmxLabel *label = htmx_label_new_for("follow-root");
	HtmxSelect *select = htmx_select_new_with_name("root");
	HtmxOption *none = htmx_option_new_with_value("0", "None yet");
	guint n = folders != NULL ? folders->len : 0;
	guint i;

	htmx_element_add_class(HTMX_ELEMENT(field), "field");
	htmx_node_set_text_content(HTMX_NODE(label), "Library folder of the books it adds");
	ADD(field, label);
	htmx_element_set_id(HTMX_ELEMENT(select), "follow-root");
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
		ADD(field, line_with_link("help", "There is no library folder for Books yet. The books can wait without one; "
			"before Axis searches for them, open ", "/storage", "Storage", ", open a disk, and add a library folder "
			"whose \"What it holds\" is Books."));
	return HTMX_NODE(field);
}

static HtmxNode *
radio(
	const gchar *name,
	const gchar *value,
	const gchar *id,
	const gchar *label_text,
	const gchar *help,
	gboolean     checked
){
	HtmxDiv *div = htmx_div_new();
	HtmxInput *input = htmx_input_new(HTMX_INPUT_RADIO);
	HtmxLabel *label = htmx_label_new_for(id);
	HtmxP *words = htmx_p_new();

	htmx_element_add_class(HTMX_ELEMENT(div), "kind-option");
	htmx_input_set_name(input, name);
	htmx_input_set_value(input, value);
	htmx_element_set_id(HTMX_ELEMENT(input), id);
	if (checked)
		htmx_element_set_attribute(HTMX_ELEMENT(input), "checked", "checked");
	htmx_node_set_text_content(HTMX_NODE(label), label_text);
	htmx_element_add_class(HTMX_ELEMENT(words), "help");
	htmx_node_set_text_content(HTMX_NODE(words), help);
	ADD(div, input);
	ADD(div, label);
	ADD(div, words);
	return HTMX_NODE(div);
}

/* What Axis says about Hardcover beside a follow: signed in or not, and
 * the refresh's share of today. */
static HtmxNode *
hardcover_line(const AxisMetaSigninStatus *status)
{
	if (status->state != AXIS_META_SIGNIN_SIGNED_IN)
		return line_with_link("notice notice-warn", "Following needs Axis signed in to Hardcover, the only details "
			"provider that lists a series' books and an author's. Sign in on the ", "/books/details",
			"Book details page", ". Until then nothing new is added.");
	{
		g_autofree gchar *text = g_strdup_printf("Today the refresh of follows has asked Hardcover %" G_GINT64_FORMAT
			" questions, of the %" G_GINT64_FORMAT " Axis has asked of its day. The share of the refresh is a setting "
			"of Books (\"Hardcover questions a day for followed series and authors\"): it caps the refresh only, and "
			"your own searches, adds and follows are not held to it.", status->share_used, status->budget_used);

		return axis_web_storage_text("help", text);
	}
}

/* ── The Series and Authors pages ───────────────────────────────── */

/*
 * What the other modules draw beside a book of a follow, for a person who is
 * not an administrator: Request, and what became of a request (the title
 * actions of web/axis-web.h, which this module only places).  Each work has
 * its own; the series and the author have none.
 */
typedef struct
{
	GHashTable       *titles;	/* title id -> AxisMetaTitle: the works listed */
	AxisWebActionRun *run;
} Beside;

static void
beside_clear(Beside *beside)
{
	g_clear_pointer(&beside->run, axis_web_actions_run_free);
	g_clear_pointer(&beside->titles, g_hash_table_unref);
}

/* On the page's worker thread. */
static void
beside_collect(
	Beside          *beside,
	AxisWeb         *web,
	const GPtrArray *follows
){
	g_autoptr(GPtrArray) shown = g_ptr_array_new();
	guint i;
	guint j;

	if (web == NULL)
		return;
	beside->titles = g_hash_table_new_full(g_int64_hash, g_int64_equal, NULL, (GDestroyNotify)axis_meta_title_free);
	for (i = 0; i < follows->len; i++) {
		const AxisBooksFollowInfo *info = g_ptr_array_index(follows, i);

		for (j = 0; info->works != NULL && j < info->works->len; j++) {
			const AxisBooksFollowWork *book = g_ptr_array_index(info->works, j);
			AxisMetaTitle *title;

			if (g_hash_table_contains(beside->titles, &book->title_id))
				continue;
			title = axis_meta_title_new(AXIS_META_KIND_BOOK);
			title->id = book->title_id;
			title->title = g_strdup(book->title);
			title->year = book->year;
			g_hash_table_insert(beside->titles, &title->id, title);
			g_ptr_array_add(shown, title);
		}
	}
	if (shown->len > 0)
		beside->run = axis_web_actions_collect(axis_web_get_actions(web), shown, AXIS_WEB_ACTION_ROW);
}

/* The pieces of @info's works, in their order (nullable HtmxNode *, each the
 * caller's); %NULL when no work has one, so that the table has no column for
 * them (the Requests module is off, or the person may ask for no book). */
static GPtrArray *
beside_render_all(
	const Beside              *beside,
	HtmxRequest               *request,
	const AxisBooksFollowInfo *info
){
	GPtrArray *pieces;
	gboolean any = FALSE;
	guint i;

	if (beside->titles == NULL || beside->run == NULL)
		return NULL;
	pieces = g_ptr_array_new();
	for (i = 0; i < info->works->len; i++) {
		const AxisBooksFollowWork *book = g_ptr_array_index(info->works, i);
		const AxisMetaTitle *title = g_hash_table_lookup(beside->titles, &book->title_id);
		HtmxNode *piece = title != NULL ? axis_web_actions_render(beside->run, request, AXIS_WEB_ACTION_ROW, title) :
			NULL;

		any = any || piece != NULL;
		g_ptr_array_add(pieces, piece);
	}
	if (!any)
		g_clear_pointer(&pieces, g_ptr_array_unref);
	return pieces;
}

typedef struct
{
	AxisBooksFollowKind   kind;
	gboolean              admin;
	GPtrArray            *follows;
	GPtrArray            *candidates;
	AxisMetaSigninStatus  status;
	AxisWeb              *web;	/* the shell: borrowed */
	Beside                beside;
	GError               *error;
} PageWork;

static void
page_work_free(gpointer data)
{
	PageWork *work = data;

	g_clear_pointer(&work->follows, g_ptr_array_unref);
	g_clear_pointer(&work->candidates, g_ptr_array_unref);
	axis_meta_signin_status_clear(&work->status);
	beside_clear(&work->beside);
	g_clear_error(&work->error);
	g_free(work);
}

static void
page_run(
	AxisBooks *self,
	gpointer   data
){
	PageWork *work = data;

	axis_meta_signin_get_status(self->meta, AXIS_META_HARDCOVER_NAME, &work->status);
	if (!axis_books_follows_list(self, work->kind, &work->follows, &work->error))
		return;
	if (!work->admin)
		beside_collect(&work->beside, work->web, work->follows);
	(void)axis_books_follow_candidates(self, work->kind, &work->candidates, &work->error);
}

/* "Wanted", "Not taken", with "Hardcover no longer lists it" when so. */
static gchar *
state_words(const AxisBooksFollowWork *book)
{
	const gchar *state;

	if (book->book_id != 0)
		state = axis_book_state_label(book->book_state);
	else if (book->removed || g_strcmp0(book->state, "added") == 0 || g_strcmp0(book->state, "managed") == 0)
		state = "Removed from Books";
	else if (book->state == NULL)
		state = "Not read yet";
	else if (g_strcmp0(book->state, "waiting") == 0)
		state = "Waiting for its date";
	else if (g_strcmp0(book->state, "unticked") == 0)
		state = "Left unticked";
	else
		state = "Not taken";
	if (book->gone)
		return g_strdup_printf("%s; Hardcover no longer lists it here", state);
	return g_strdup(state);
}

/* Why a work the follow has no book of is not taken. */
static const gchar *
why_words(const AxisBooksFollowWork *book)
{
	if (book->reason != NULL && g_strcmp0(book->state, "added") != 0 && g_strcmp0(book->state, "managed") != 0)
		return book->reason;
	if (book->removed || g_strcmp0(book->state, "added") == 0 || g_strcmp0(book->state, "managed") == 0)
		return "A person removed it from Books, and no follow adds it again. To have it again, add it from Add.";
	if (g_strcmp0(book->state, "unticked") == 0)
		return "You left it unticked when the follow began.";
	return "";
}

static HtmxNode *
works_table(
	HtmxRequest               *request,
	const Beside              *beside,
	const AxisBooksFollowInfo *info
){
	static const AxisWebColumn series_columns[] = {
		{ "Place", AXIS_WEB_COL_TEXT },
		{ "Book", AXIS_WEB_COL_NAME },
		{ "State", AXIS_WEB_COL_TEXT },
		{ "Why it is not taken", AXIS_WEB_COL_WIDE },
		{ NULL, 0 }
	};
	static const AxisWebColumn author_columns[] = {
		{ "Book", AXIS_WEB_COL_NAME },
		{ "First published", AXIS_WEB_COL_TEXT },
		{ "State", AXIS_WEB_COL_TEXT },
		{ "Why it is not taken", AXIS_WEB_COL_WIDE },
		{ NULL, 0 }
	};
	/* The same for a person who may ask for a book. */
	static const AxisWebColumn series_ask_columns[] = {
		{ "Place", AXIS_WEB_COL_TEXT },
		{ "Book", AXIS_WEB_COL_NAME },
		{ "State", AXIS_WEB_COL_TEXT },
		{ "Why it is not taken", AXIS_WEB_COL_WIDE },
		{ "Request", AXIS_WEB_COL_CONTROLS },
		{ NULL, 0 }
	};
	static const AxisWebColumn author_ask_columns[] = {
		{ "Book", AXIS_WEB_COL_NAME },
		{ "First published", AXIS_WEB_COL_TEXT },
		{ "State", AXIS_WEB_COL_TEXT },
		{ "Why it is not taken", AXIS_WEB_COL_WIDE },
		{ "Request", AXIS_WEB_COL_CONTROLS },
		{ NULL, 0 }
	};
	gboolean series = info->kind == AXIS_BOOKS_FOLLOW_SERIES;
	g_autoptr(GPtrArray) pieces = beside_render_all(beside, request, info);
	HtmxNode *table = axis_web_table_new(series ? "follow-series-books" : "follow-author-books", pieces != NULL ?
		(series ? series_ask_columns : author_ask_columns) : series ? series_columns : author_columns);
	HtmxTbody *body = htmx_tbody_new();
	guint i;

	for (i = 0; i < info->works->len; i++) {
		const AxisBooksFollowWork *book = g_ptr_array_index(info->works, i);
		g_autofree gchar *state = state_words(book);
		g_autofree gchar *year = book->year > 0 ? g_strdup_printf("%d", book->year) : g_strdup("");
		HtmxTr *row = htmx_tr_new();
		HtmxTd *name = htmx_td_new();
		HtmxBdi *bdi = htmx_bdi_new();

		if (series)
			ADD(row, htmx_td_new_with_text(book->position != NULL ? book->position : ""));
		htmx_node_set_text_content(HTMX_NODE(bdi), book->title != NULL ? book->title : "?");
		if (book->book_id != 0) {
			g_autofree gchar *href = g_strdup_printf("/books/%" G_GINT64_FORMAT, book->book_id);
			HtmxA *link = htmx_a_new_with_href(href);

			ADD(link, bdi);
			ADD(name, link);
		} else {
			ADD(name, bdi);
		}
		if (series && book->year > 0) {
			g_autofree gchar *when = g_strdup_printf(" (%d)", book->year);

			ADD(name, span_text(when));
		}
		ADD(row, name);
		if (!series)
			ADD(row, htmx_td_new_with_text(year));
		ADD(row, htmx_td_new_with_text(state));
		ADD(row, htmx_td_new_with_text(book->book_id != 0 ? "" : why_words(book)));
		if (pieces != NULL) {
			HtmxTd *ask = htmx_td_new();
			HtmxNode *piece = g_ptr_array_index(pieces, i);

			if (piece != NULL)
				ADD(ask, piece);
			ADD(row, ask);
		}
		ADD(body, row);
	}
	ADD(table, body);
	return table;
}

static HtmxNode *
follow_card(
	HtmxRequest               *request,
	PageWork                  *work,
	const AxisBooksFollowInfo *info
){
	HtmxNode *card = axis_web_storage_card(info->name);
	HtmxNode *facts = axis_web_browser_facts_new();
	g_autofree gchar *id = g_strdup_printf("follow-%" G_GINT64_FORMAT, info->id);
	g_autofree gchar *kind = g_strdup(info->kind == AXIS_BOOKS_FOLLOW_SERIES ? "series" : "author");
	g_autofree gchar *followed = axis_web_storage_format_time(info->followed_us, "");
	g_autofree gchar *read = axis_web_storage_format_time(info->refreshed_us, "Not yet");
	g_autofree gchar *next = axis_web_storage_format_time(info->next_us, "");
	gboolean series = info->kind == AXIS_BOOKS_FOLLOW_SERIES;

	htmx_element_set_id(HTMX_ELEMENT(card), id);
	if (series)
		axis_web_browser_fact(facts, "Takes", info->main_only ? "The main books: each with a whole number in the "
			"series, not a compilation" : "Every book of the series, novellas and compilations too");
	else
		axis_web_browser_fact(facts, "Takes", info->all ? "All books (the ones left ticked when it began), then each "
			"book first published on or after the day the follow began" : "Only new books: each book first published "
			"on or after the day the follow began");
	axis_web_browser_fact(facts, "Format profile", info->profile != NULL ? info->profile : "?");
	axis_web_browser_fact(facts, "Library folder", info->root != NULL ? info->root : "None yet");
	if (info->followed_by != NULL) {
		g_autofree gchar *text = g_strdup_printf("%s, by %s", followed, info->followed_by);

		axis_web_browser_fact(facts, "Followed", text);
	} else {
		axis_web_browser_fact(facts, "Followed", followed);
	}
	axis_web_browser_fact(facts, "Read at Hardcover", read);
	axis_web_browser_fact(facts, "Read again", next);
	if (!info->started)
		axis_web_browser_fact(facts, "Start", "Not finished: Axis adds the books as they were chosen when the follow "
			"began, at its next read or when you choose Read it again now.");
	if (info->failures > 0) {
		g_autofree gchar *text = g_strdup_printf("The last %d read%s failed: %s", info->failures,
			info->failures == 1 ? "" : "s", info->last_error != NULL ? info->last_error : "Hardcover did not answer.");

		axis_web_browser_fact(facts, "Problem", text);
	} else if (info->last_error != NULL) {
		g_autofree gchar *text = g_strdup_printf("The last read failed: %s Not counted as a problem of this follow: it "
			"may be Hardcover's for every follow, which the Book details page says.", info->last_error);

		axis_web_browser_fact(facts, "Last read", text);
	}
	ADD(card, facts);
	if (info->works == NULL)
		return card;
	if (info->works->len == 0)
		ADD(card, axis_web_storage_text(NULL, series ? "Hardcover lists no book of it yet." :
			"No book of the author's is new since the follow began."));
	else
		ADD(card, works_table(request, &work->beside, info));
	if (!series && info->earlier > 0) {
		g_autofree gchar *text = g_strdup_printf("%u earlier book%s of the author's %s not taken: Hardcover listed "
			"them before the follow began.", info->earlier, info->earlier == 1 ? "" : "s",
			info->earlier == 1 ? "is" : "are");

		ADD(card, axis_web_storage_text("help", text));
	}
	if (work->admin) {
		g_autofree gchar *refresh = g_strdup_printf("/books/follows/%" G_GINT64_FORMAT "/refresh", info->id);
		g_autofree gchar *remove = g_strdup_printf("/books/follows/%" G_GINT64_FORMAT "/remove", info->id);
		g_autofree gchar *box = g_strdup_printf("follow-%" G_GINT64_FORMAT "-books", info->id);
		HtmxForm *again = post_form(request, refresh);
		HtmxForm *stop = post_form(request, remove);

		ADD(again, hidden("kind", kind));
		ADD(again, submit_button("Read it again now", NULL));
		ADD(card, again);
		ADD(card, axis_web_storage_text("help", "Stop following keeps every book the follow added in Books. Tick the "
			"box to remove, as well, each book it added that has nothing anywhere: no file of it in any state, none in "
			"a Calibre library, none handed over, and no download, search or import under way. A book that another "
			"follow also lists stays. Nothing on disk is deleted either way."));
		ADD(stop, hidden("kind", kind));
		ADD(stop, axis_web_storage_checkbox_full(box, "Also remove the books it added that have no file", "books", FALSE,
			FALSE));
		ADD(stop, submit_button("Stop following", "button-danger"));
		ADD(card, stop);
	}
	return card;
}

static HtmxNode *
candidates_card(
	PageWork *work
){
	gboolean series = work->kind == AXIS_BOOKS_FOLLOW_SERIES;
	HtmxNode *card = axis_web_storage_card(series ? "Series of your books" : "Authors of your books");
	guint n = work->candidates != NULL ? work->candidates->len : 0;
	guint i;

	htmx_element_set_id(HTMX_ELEMENT(card), "candidates");
	if (n == 0) {
		ADD(card, axis_web_storage_text(NULL, series ? "No book in Books is in a series that you do not follow." :
			"No author of a book in Books is one you do not follow."));
		return card;
	}
	ADD(card, axis_web_storage_text("help", series ? "The series of the books Axis manages, the most books first." :
		"The authors of the books Axis manages, the most books first."));
	{
		HtmxUl *list = htmx_ul_new();

		for (i = 0; i < n; i++) {
			const AxisBooksFollowTarget *target = g_ptr_array_index(work->candidates, i);
			g_autofree gchar *count = g_strdup_printf(" (%u book%s in Books)", target->books, target->books == 1 ? "" :
				"s");
			HtmxLi *item = htmx_li_new();
			HtmxBdi *name = htmx_bdi_new();

			htmx_node_set_text_content(HTMX_NODE(name), target->name);
			ADD(item, name);
			ADD(item, span_text(count));
			if (target->key == NULL) {
				ADD(item, span_text(series ? ": Hardcover does not know this series by a key, so it cannot be "
					"followed." : ": Hardcover does not know this author by a key, so they cannot be followed."));
			} else if (work->admin) {
				g_autofree gchar *href = g_strdup_printf("%s/follow?%s=%" G_GINT64_FORMAT, path_of(work->kind),
					series ? "series" : "author", target->id);

				ADD(item, span_text(": "));
				ADD(item, axis_web_browser_link(href, series ? "Follow this series" : "Follow this author"));
			}
			ADD(list, item);
		}
		ADD(card, list);
	}
	return card;
}

/* The follows past the first AXIS_BOOKS_FOLLOWS_SHOWN, by name, each
 * linking to its own page. */
static HtmxNode *
more_card(PageWork *work)
{
	gboolean series = work->kind == AXIS_BOOKS_FOLLOW_SERIES;
	HtmxNode *card = axis_web_storage_card(series ? "More followed series" : "More followed authors");
	HtmxUl *list = htmx_ul_new();
	g_autofree gchar *text = g_strdup_printf("The page shows the books of the first %d follows, by name. Each of "
		"these opens on a page of its own.", AXIS_BOOKS_FOLLOWS_SHOWN);
	guint i;

	htmx_element_set_id(HTMX_ELEMENT(card), "more-follows");
	ADD(card, axis_web_storage_text("help", text));
	for (i = AXIS_BOOKS_FOLLOWS_SHOWN; i < work->follows->len; i++) {
		const AxisBooksFollowInfo *info = g_ptr_array_index(work->follows, i);
		g_autofree gchar *href = follow_href(info->id);
		HtmxLi *item = htmx_li_new();

		ADD(item, axis_web_browser_link(href, info->name));
		if (info->failures >= AXIS_BOOKS_FOLLOW_NOTICE_AFTER)
			ADD(item, span_text(": its reads fail"));
		ADD(list, item);
	}
	ADD(card, list);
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
	gboolean series = work->kind == AXIS_BOOKS_FOLLOW_SERIES;
	HtmxHeading *h1;
	guint i;

	(void)self;
	if (work->error != NULL)
		return axis_web_internal_error(request, work->error);
	h1 = htmx_h1_new();
	htmx_node_set_text_content(HTMX_NODE(h1), series ? "Series" : "Authors");
	ADD(content, h1);
	ADD(content, axis_web_page_intro(series ?
		"The book series you follow. Axis adds each main book of a followed series that it does not manage yet, now "
		"and as Hardcover lists more, with the follow's format profile and library folder; the list of each says "
		"what it took and why it left a book out. A book you removed or stopped stays as you left it." :
		"The authors you follow. With \"Only new books\" Axis adds each book of the author first published after the "
		"follow began; with \"All books\" it first added the books you left ticked. Each list says what Axis took "
		"and why it left a book out. A book you removed or stopped stays as you left it."));
	if (g_strcmp0(done, "followed") == 0)
		ADD(content, axis_web_storage_text("notice notice-ok", "Followed. The list below says which books Axis "
			"added, and why it left any out."));
	else if (g_strcmp0(done, "read") == 0)
		ADD(content, axis_web_storage_text("notice notice-ok", "Read again at Hardcover. Any new book is in the list "
			"below."));
	else if (g_strcmp0(done, "unfollowed") == 0)
		ADD(content, axis_web_storage_text("notice notice-ok", "No longer followed. The books it added stay in Books, "
			"but those you asked to remove with no file."));
	ADD(content, hardcover_line(&work->status));
	if (work->follows->len == 0)
		ADD(content, axis_web_storage_text("no-results", series ? "You follow no series yet. Open a book of one and "
			"choose Follow this series, or choose one below." : "You follow no author yet. Open a book of theirs and "
			"choose Follow this author, or choose one below."));
	for (i = 0; i < work->follows->len; i++) {
		const AxisBooksFollowInfo *info = g_ptr_array_index(work->follows, i);

		if (info->works != NULL)
			ADD(content, follow_card(request, work, info));
	}
	if (work->follows->len > AXIS_BOOKS_FOLLOWS_SHOWN)
		ADD(content, more_card(work));
	ADD(content, candidates_card(work));
	return axis_web_page_respond(request, series ? "Series" : "Authors", HTMX_NODE(content));
}

static HtmxResponse *
start_page(
	HtmxRequest         *request,
	AxisBooks           *self,
	AxisBooksFollowKind  kind
){
	PageWork *work = g_new0(PageWork, 1);

	work->kind = kind;
	work->admin = axis_web_request_is_admin(request);
	work->web = axis_web_from_request(request);
	return axis_books_web_dispatch(self, request, page_run, page_done, work, page_work_free);
}

static HtmxResponse *
handle_series(HtmxRequest *request, GHashTable *params, gpointer user_data)
{
	(void)params;
	return start_page(request, user_data, AXIS_BOOKS_FOLLOW_SERIES);
}

static HtmxResponse *
handle_authors(HtmxRequest *request, GHashTable *params, gpointer user_data)
{
	(void)params;
	return start_page(request, user_data, AXIS_BOOKS_FOLLOW_AUTHOR);
}

/* ── A follow's own page ────────────────────────────────────────── */

typedef struct
{
	gint64                id;
	gboolean              admin;
	AxisBooksFollowInfo  *info;
	AxisMetaSigninStatus  status;
	AxisWeb              *web;	/* the shell: borrowed */
	Beside                beside;
	gint64                user_id;
	gboolean              may;	/* takes books: Send to Kindle's card */
	AxisBooksFollowSend   send;
	GError               *error;
} OneWork;

static void
one_work_free(gpointer data)
{
	OneWork *work = data;

	beside_clear(&work->beside);
	axis_books_follow_send_clear(&work->send);
	axis_books_follow_info_free(work->info);
	axis_meta_signin_status_clear(&work->status);
	g_clear_error(&work->error);
	g_free(work);
}

static void
one_run(
	AxisBooks *self,
	gpointer   data
){
	OneWork *work = data;

	axis_meta_signin_get_status(self->meta, AXIS_META_HARDCOVER_NAME, &work->status);
	if (axis_books_follow_get(self, work->id, &work->info, &work->error) && work->info != NULL && !work->admin) {
		g_autoptr(GPtrArray) follows = g_ptr_array_new();

		g_ptr_array_add(follows, work->info);
		beside_collect(&work->beside, work->web, follows);
	}
	/* "Send its new books to <device> when they arrive" (stage 2b). */
	if (work->info != NULL && work->may && work->error == NULL &&
	    !axis_books_follow_send_read(self, work->id, work->user_id, &work->send, &work->error))
		return;
}

static HtmxResponse *
one_done(
	AxisBooks   *self,
	HtmxRequest *request,
	gpointer     data
){
	OneWork *work = data;
	g_autoptr(HtmxDiv) content = htmx_div_new();
	const gchar *done = htmx_request_get_query_param(request, "done");
	g_autofree gchar *heading = NULL;
	PageWork page;
	HtmxHeading *h1;
	gboolean series;

	(void)self;
	if (work->error != NULL)
		return axis_web_internal_error(request, work->error);
	if (work->info == NULL)
		return axis_web_error_respond_link(request, 404, "Not found", "There is no such follow: it may have been "
			"stopped. The Series and Authors pages list the follows there are.", AXIS_BOOKS_SERIES_PATH,
			"Open the Series page");
	series = work->info->kind == AXIS_BOOKS_FOLLOW_SERIES;
	heading = g_strdup_printf(series ? "The followed series %s" : "The followed author %s", work->info->name);
	h1 = htmx_h1_new();
	htmx_node_set_text_content(HTMX_NODE(h1), heading);
	ADD(content, h1);
	ADD(content, line_with_link(NULL, series ? "A followed series, with its books and what Axis took of them. All the "
		"follows of series are on the " : "A followed author, with their books and what Axis took of them. All the "
		"follows of authors are on the ", path_of(work->info->kind), series ? "Series page" : "Authors page", "."));
	if (g_strcmp0(done, "followed") == 0)
		ADD(content, axis_web_storage_text("notice notice-ok", "Followed. The list below says which books Axis "
			"added, and why it left any out."));
	else if (g_strcmp0(done, "read") == 0)
		ADD(content, axis_web_storage_text("notice notice-ok", "Read again at Hardcover. Any new book is in the list "
			"below."));
	ADD(content, hardcover_line(&work->status));
	memset(&page, 0, sizeof(page));
	page.kind = work->info->kind;
	page.admin = work->admin;
	page.beside = work->beside;	/* (borrowed) */
	ADD(content, follow_card(request, &page, work->info));
	{
		HtmxNode *send = axis_books_mail_follow_card(request, work->id, &work->send);

		if (send != NULL)
			ADD(content, send);
	}
	return axis_web_page_respond(request, heading, HTMX_NODE(content));
}

static HtmxResponse *
handle_follow_page(HtmxRequest *request, GHashTable *params, gpointer user_data)
{
	gint64 id = number_of(params != NULL ? g_hash_table_lookup(params, "id") : NULL);
	OneWork *work;

	if (id <= 0)
		return axis_web_error_respond_link(request, 404, "Not found", "There is no such follow.",
			AXIS_BOOKS_SERIES_PATH, "Open the Series page");
	work = g_new0(OneWork, 1);
	work->id = id;
	work->admin = axis_web_request_is_admin(request);
	work->web = axis_web_from_request(request);
	work->user_id = axis_web_request_get_user_id(request);
	work->may = axis_web_request_may_handle_books(request);
	return axis_books_web_dispatch(user_data, request, one_run, one_done, work, one_work_free);
}

/* ── The form that follows ──────────────────────────────────────── */

typedef struct
{
	AxisBooksFollowKind     kind;
	gint64                  id;
	AxisBooksFollowTarget  *target;
	GPtrArray              *profiles;
	GPtrArray              *folders;
	AxisMetaSigninStatus    status;
	GError                 *error;
} FormWork;

static void
form_work_free(gpointer data)
{
	FormWork *work = data;

	axis_books_follow_target_free(work->target);
	g_clear_pointer(&work->profiles, g_ptr_array_unref);
	g_clear_pointer(&work->folders, g_ptr_array_unref);
	axis_meta_signin_status_clear(&work->status);
	g_clear_error(&work->error);
	g_free(work);
}

static void
form_run(
	AxisBooks *self,
	gpointer   data
){
	FormWork *work = data;

	axis_meta_signin_get_status(self->meta, AXIS_META_HARDCOVER_NAME, &work->status);
	(void)(axis_books_follow_target(self, work->kind, work->id, &work->target, &work->error) &&
		axis_books_profiles(self, &work->profiles, &work->error) &&
		axis_books_folders(self, &work->folders, &work->error));
}

static HtmxResponse *
form_done(
	AxisBooks   *self,
	HtmxRequest *request,
	gpointer     data
){
	FormWork *work = data;
	g_autoptr(HtmxDiv) content = htmx_div_new();
	gboolean series = work->kind == AXIS_BOOKS_FOLLOW_SERIES;
	g_autofree gchar *heading = NULL;
	g_autofree gchar *action = NULL;
	HtmxHeading *h1;
	HtmxForm *form;

	(void)self;
	if (work->error != NULL)
		return axis_web_internal_error(request, work->error);
	if (work->target == NULL)
		return axis_web_error_respond_link(request, 404, "Not found", series ? "There is no such series." :
			"There is no such author.", path_of(work->kind), series ? "Open the Series page" : "Open the Authors page");
	if (work->target->follow_id != 0) {
		g_autofree gchar *href = follow_href(work->target->follow_id);

		return axis_web_error_respond_link(request, 409, "Followed already", series ? "You follow this series "
			"already." : "You follow this author already.", href, "Open the follow");
	}
	if (work->target->key == NULL)
		return axis_web_error_respond_link(request, 400, "Cannot be followed", series ? "Hardcover does not know "
			"this series by a key of its own, so Axis cannot ask it for the series' books." : "Hardcover does not "
			"know this author by a key of its own, so Axis cannot ask it for their books.", path_of(work->kind),
			series ? "Open the Series page" : "Open the Authors page");
	heading = g_strdup_printf(series ? "Follow the series %s" : "Follow the author %s", work->target->name);
	h1 = htmx_h1_new();
	htmx_node_set_text_content(HTMX_NODE(h1), heading);
	ADD(content, h1);
	ADD(content, axis_web_page_intro(series ?
		"Axis asks Hardcover for the series' books now and adds each main book that it does not manage yet, then "
		"looks once a day for one Hardcover lists later. A book Axis manages already stays as it is." :
		"Axis asks Hardcover for the author's books and looks once a day for a new one. A book Axis manages already "
		"stays as it is."));
	if (work->status.state != AXIS_META_SIGNIN_SIGNED_IN)
		ADD(content, hardcover_line(&work->status));
	action = g_strdup_printf("%s/follow", path_of(work->kind));
	form = post_form(request, action);
	htmx_element_set_id(HTMX_ELEMENT(form), "follow-form");
	ADD(form, hidden_int(series ? "series" : "author", work->target->id));
	ADD(form, profile_field(work->profiles, 0));
	ADD(form, folder_field(work->folders, -1));
	if (series) {
		ADD(form, axis_web_storage_checkbox_full("follow-main-only", "Only main books", "main_only", FALSE, TRUE));
		ADD(form, axis_web_storage_text("help", "A main book has a whole number in the series (1, 2, 3) and is "
			"neither a compilation nor a part of a book. Untick it to add novellas between them (2.5) and "
			"compilations too."));
		ADD(form, submit_button("Follow this series", "button-primary"));
	} else {
		ADD(form, radio("mode", "new", "follow-mode-new", "Only new books", "Axis adds nothing now, and adds each "
			"book of the author first published from today on, in a language the format profile takes.", TRUE));
		ADD(form, radio("mode", "all", "follow-mode-all", "All books", "Axis first lists every book of the author's "
			"that Hardcover knows, with the ones it would leave out unticked and why (a compilation, another "
			"language, already managed or in the library, a summary or a guide). It adds only the ones you leave "
			"ticked, and after that only new books.", FALSE));
		ADD(form, submit_button("Follow this author", "button-primary"));
	}
	ADD(content, form);
	return axis_web_page_respond(request, heading, HTMX_NODE(content));
}

static HtmxResponse *
start_form(
	HtmxRequest         *request,
	AxisBooks           *self,
	AxisBooksFollowKind  kind
){
	gint64 id = number_of(htmx_request_get_query_param(request, kind == AXIS_BOOKS_FOLLOW_SERIES ? "series" :
		"author"));
	FormWork *work;

	if (id <= 0)
		return axis_web_error_respond_link(request, 404, "Not found", kind == AXIS_BOOKS_FOLLOW_SERIES ?
			"Choose a series to follow." : "Choose an author to follow.", path_of(kind),
			kind == AXIS_BOOKS_FOLLOW_SERIES ? "Open the Series page" : "Open the Authors page");
	work = g_new0(FormWork, 1);
	work->kind = kind;
	work->id = id;
	return axis_books_web_dispatch(self, request, form_run, form_done, work, form_work_free);
}

static HtmxResponse *
handle_series_form(HtmxRequest *request, GHashTable *params, gpointer user_data)
{
	(void)params;
	return start_form(request, user_data, AXIS_BOOKS_FOLLOW_SERIES);
}

static HtmxResponse *
handle_author_form(HtmxRequest *request, GHashTable *params, gpointer user_data)
{
	(void)params;
	return start_form(request, user_data, AXIS_BOOKS_FOLLOW_AUTHOR);
}

/* ── Following ──────────────────────────────────────────────────── */

typedef struct
{
	AxisBooksFollowSpec  spec;
	gboolean             review;	/* "All books", not reviewed yet: the list only */
	gchar               *user;
	gint64               follow_id;
	guint                added;
	gchar               *name;	/* the review's */
	GPtrArray           *works;	/* the review's */
	GError              *error;
} StartWork;

static void
start_work_free(gpointer data)
{
	StartWork *work = data;

	g_clear_pointer(&work->spec.listed, g_array_unref);
	g_clear_pointer(&work->spec.picked, g_array_unref);
	g_free(work->user);
	g_free(work->name);
	g_clear_pointer(&work->works, g_ptr_array_unref);
	g_clear_error(&work->error);
	g_free(work);
}

static void
start_run(
	AxisBooks *self,
	gpointer   data
){
	StartWork *work = data;

	if (work->review)
		(void)axis_books_author_review(self, work->spec.target_id, work->spec.profile_id, &work->name, &work->works,
			&work->error);
	else
		(void)axis_books_follow_start(self, &work->spec, work->user, &work->follow_id, &work->added, &work->error);
}

/* An error of a follow, as a page: a choice, or Hardcover. */
static HtmxResponse *
follow_error(
	HtmxRequest         *request,
	AxisBooksFollowKind  kind,
	const GError        *error
){
	g_autofree gchar *message = g_strdup_printf("%c%s%s", g_ascii_toupper(error->message[0]), error->message + 1,
		g_str_has_suffix(error->message, ".") ? "" : ".");

	if (error->domain == AXIS_BOOKS_ERROR)
		return axis_web_error_respond_link(request, error->code == AXIS_BOOKS_ERROR_NOT_FOUND ? 404 :
			error->code == AXIS_BOOKS_ERROR_EXISTS ? 409 : 400, "Not followed", message, path_of(kind),
			kind == AXIS_BOOKS_FOLLOW_SERIES ? "Open the Series page" : "Open the Authors page");
	if (error->domain == AXIS_META_ERROR) {
		g_autofree gchar *text = g_strdup_printf("Hardcover could not be asked, so nothing was followed or added: %s",
			message);

		return axis_web_error_respond_link(request, 503, "Not followed", text, "/books/details",
			"Open the Book details page");
	}
	return axis_web_internal_error(request, error);
}

/* The review of "All books": every work of the author's, the ones Axis
 * would leave out unticked with the reason beside each; nothing is added
 * until the form is sent. */
static HtmxResponse *
review_page(
	HtmxRequest *request,
	StartWork   *work
){
	static const AxisWebColumn columns[] = {
		{ "Add", AXIS_WEB_COL_ACTIONS },
		{ "Book", AXIS_WEB_COL_NAME },
		{ "First published", AXIS_WEB_COL_TEXT },
		{ "Why it is unticked", AXIS_WEB_COL_WIDE },
		{ NULL, 0 }
	};
	g_autoptr(HtmxDiv) content = htmx_div_new();
	g_autofree gchar *heading = g_strdup_printf("Follow the author %s: all books", work->name);
	HtmxHeading *h1 = htmx_h1_new();
	HtmxForm *form = post_form(request, AXIS_BOOKS_AUTHORS_PATH "/follow");
	HtmxNode *table = axis_web_table_new("follow-review", columns);
	HtmxTbody *body = htmx_tbody_new();
	guint ticked = 0;
	guint i;

	htmx_node_set_text_content(HTMX_NODE(h1), heading);
	ADD(content, h1);
	ADD(content, axis_web_page_intro("Every book of the author's that Hardcover lists, the newest first. Axis "
		"unticked the ones it would leave out, and says why beside each. Nothing is added until you choose Follow "
		"and add the ticked books; after that Axis adds only books first published from today on."));
	htmx_element_set_id(HTMX_ELEMENT(form), "follow-review");
	ADD(form, hidden_int("author", work->spec.target_id));
	ADD(form, hidden_int("profile", work->spec.profile_id));
	ADD(form, hidden_int("root", work->spec.root_id));
	ADD(form, hidden("mode", "all"));
	ADD(form, hidden("reviewed", "yes"));
	for (i = 0; i < work->works->len && i < MAX_PICKS; i++) {
		const AxisBooksFollowWork *book = g_ptr_array_index(work->works, i);
		g_autofree gchar *listed = g_strdup_printf(LISTED "%" G_GINT64_FORMAT, book->title_id);
		g_autofree gchar *pick = g_strdup_printf(PICK "%" G_GINT64_FORMAT, book->title_id);
		g_autofree gchar *id = g_strdup_printf("pick-%" G_GINT64_FORMAT, book->title_id);
		g_autofree gchar *year = book->year > 0 ? g_strdup_printf("%d%s", book->year, book->future ? ", not out yet" :
			"") : g_strdup(book->future ? "Not out yet" : "");
		g_autofree gchar *aria = g_strdup_printf("Add %s", book->title != NULL ? book->title : "this book");
		gboolean take = book->reason == NULL && book->book_id == 0;
		HtmxTr *row = htmx_tr_new();
		HtmxTd *box = htmx_td_new();
		HtmxTd *name = htmx_td_new();
		HtmxInput *input = htmx_input_new(HTMX_INPUT_CHECKBOX);
		HtmxLabel *label = htmx_label_new_for(id);
		HtmxBdi *bdi = htmx_bdi_new();

		ADD(form, hidden(listed, "yes"));
		htmx_element_set_id(HTMX_ELEMENT(input), id);
		htmx_input_set_name(input, pick);
		htmx_input_set_value(input, "yes");
		htmx_element_set_attribute(HTMX_ELEMENT(input), "aria-label", aria);
		if (take) {
			htmx_element_set_attribute(HTMX_ELEMENT(input), "checked", "checked");
			ticked++;
		}
		/* A book Axis manages is never added again. */
		if (book->book_id != 0)
			htmx_element_set_attribute(HTMX_ELEMENT(input), "disabled", "disabled");
		ADD(box, input);
		ADD(row, box);
		htmx_node_set_text_content(HTMX_NODE(bdi), book->title != NULL ? book->title : "?");
		ADD(label, bdi);
		ADD(name, label);
		ADD(row, name);
		ADD(row, htmx_td_new_with_text(year));
		ADD(row, htmx_td_new_with_text(book->reason != NULL ? book->reason : ""));
		ADD(body, row);
	}
	ADD(table, body);
	if (work->works->len == 0) {
		g_object_unref(table);
		ADD(form, axis_web_storage_text(NULL, "Hardcover lists no book of the author's. Following still adds each "
			"new one it lists."));
	} else {
		g_autofree gchar *count = g_strdup_printf("%u of %u books are ticked.", ticked, work->works->len);

		ADD(form, table);
		ADD(form, axis_web_storage_text("help", count));
	}
	ADD(form, submit_button("Follow and add the ticked books", "button-primary"));
	ADD(content, form);
	return axis_web_page_respond(request, heading, HTMX_NODE(content));
}

static HtmxResponse *
start_done(
	AxisBooks   *self,
	HtmxRequest *request,
	gpointer     data
){
	StartWork *work = data;
	g_autofree gchar *path = NULL;

	(void)self;
	/* Followed, its start not finished: the follow is kept with the
	 * choice, and finishes it later. */
	if (work->error != NULL && work->follow_id != 0) {
		g_autofree gchar *href = follow_href(work->follow_id);
		g_autofree gchar *text = g_strdup_printf("Followed, but not all of its books could be added yet: %s%s Axis "
			"finishes the start as you chose it at the next read of the follow, or when you choose Read it again now "
			"on its page.", work->error->message, g_str_has_suffix(work->error->message, ".") ? "" : ".");

		axis_web_storage_audit(request, "%s %" G_GINT64_FORMAT " followed (follow %" G_GINT64_FORMAT ", start not "
			"finished)", work->spec.kind == AXIS_BOOKS_FOLLOW_SERIES ? "series" : "author", work->spec.target_id,
			work->follow_id);
		return axis_web_error_respond_link(request, 503, "Followed, not finished", text, href, "Open the follow");
	}
	if (work->error != NULL)
		return follow_error(request, work->spec.kind, work->error);
	if (work->review)
		return review_page(request, work);
	axis_web_storage_audit(request, "%s %" G_GINT64_FORMAT " followed (follow %" G_GINT64_FORMAT ", %u books added)",
		work->spec.kind == AXIS_BOOKS_FOLLOW_SERIES ? "series" : "author", work->spec.target_id, work->follow_id, work->added);
	path = follow_href(work->follow_id);
	return axis_web_place_redirect(request, path, "followed", NULL);
}

/* The ids of the form's fields named @prefix<id> with the value "yes";
 * FALSE when there are too many or one is not a number. */
static gboolean
form_ids(
	HtmxRequest  *request,
	const gchar  *prefix,
	GArray      **out
){
	GHashTable *fields = htmx_request_get_form_data(request);
	GHashTableIter iter;
	gpointer key;
	gpointer value;

	*out = g_array_new(FALSE, FALSE, sizeof(gint64));
	if (fields == NULL)
		return TRUE;
	g_hash_table_iter_init(&iter, fields);
	while (g_hash_table_iter_next(&iter, &key, &value)) {
		gint64 id;

		if (!g_str_has_prefix(key, prefix) || g_strcmp0(value, "yes") != 0)
			continue;
		id = number_of((const gchar *)key + strlen(prefix));
		if (id <= 0 || (*out)->len >= MAX_PICKS)
			return FALSE;
		g_array_append_val(*out, id);
	}
	return TRUE;
}

static HtmxResponse *
start_follow(
	HtmxRequest         *request,
	AxisBooks           *self,
	AxisBooksFollowKind  kind
){
	StartWork *work = g_new0(StartWork, 1);
	gboolean series = kind == AXIS_BOOKS_FOLLOW_SERIES;
	const gchar *mode = htmx_request_get_form_value(request, "mode");

	work->spec.kind = kind;
	work->spec.target_id = number_of(htmx_request_get_form_value(request, series ? "series" : "author"));
	work->spec.profile_id = MAX(number_of(htmx_request_get_form_value(request, "profile")), 0);
	work->spec.root_id = MAX(number_of(htmx_request_get_form_value(request, "root")), 0);
	work->spec.main_only = axis_web_storage_form_yes(request, "main_only");
	work->spec.all = !series && g_strcmp0(mode, "all") == 0;
	work->user = g_strdup(axis_web_request_get_username(request));
	if (work->spec.target_id <= 0 || (!series && g_strcmp0(mode, "new") != 0 && g_strcmp0(mode, "all") != 0)) {
		start_work_free(work);
		return axis_web_error_respond_link(request, 400, "Not followed", series ? "Choose a series to follow." :
			"Choose an author to follow, and whether Axis takes only new books or all books.", path_of(kind),
			series ? "Open the Series page" : "Open the Authors page");
	}
	if (work->spec.all) {
		work->review = !axis_web_storage_form_yes(request, "reviewed");
		if (!work->review && (!form_ids(request, LISTED, &work->spec.listed) ||
		    !form_ids(request, PICK, &work->spec.picked))) {
			start_work_free(work);
			return axis_web_error_respond_link(request, 400, "Not followed", "The list of books sent is not one "
				"this page made.", AXIS_BOOKS_AUTHORS_PATH, "Open the Authors page");
		}
	}
	return axis_books_web_dispatch(self, request, start_run, start_done, work, start_work_free);
}

static HtmxResponse *
handle_follow_series(HtmxRequest *request, GHashTable *params, gpointer user_data)
{
	(void)params;
	return start_follow(request, user_data, AXIS_BOOKS_FOLLOW_SERIES);
}

static HtmxResponse *
handle_follow_author(HtmxRequest *request, GHashTable *params, gpointer user_data)
{
	(void)params;
	return start_follow(request, user_data, AXIS_BOOKS_FOLLOW_AUTHOR);
}

/* ── Reading again, ending ──────────────────────────────────────── */

typedef struct
{
	gint64               id;
	gboolean             remove;
	gboolean             books;
	gchar               *user;
	AxisBooksFollowKind  kind;
	guint                count;
	GError              *error;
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
	g_autoptr(AxisDbResult) kind = NULL;
	g_autofree gchar *id = g_strdup_printf("%" G_GINT64_FORMAT, work->id);
	const gchar *params[1];

	params[0] = id;
	if (!axis_db_pool_exec(self->pool, "SELECT kind FROM book_follow WHERE id = $1::bigint", 1, params, &kind,
	        &work->error))
		return;
	if (axis_db_result_get_n_rows(kind) == 0) {
		g_set_error_literal(&work->error, AXIS_BOOKS_ERROR, AXIS_BOOKS_ERROR_NOT_FOUND, "there is no such follow");
		return;
	}
	work->kind = g_strcmp0(axis_db_result_get_text(kind, 0, 0), "series") == 0 ? AXIS_BOOKS_FOLLOW_SERIES :
		AXIS_BOOKS_FOLLOW_AUTHOR;
	if (work->remove)
		(void)axis_books_follow_remove(self, work->id, work->books, work->user, &work->count, &work->error);
	else
		(void)axis_books_follow_refresh_now(self, work->id, work->user, &work->count, &work->error);
}

static HtmxResponse *
act_done(
	AxisBooks   *self,
	HtmxRequest *request,
	gpointer     data
){
	ActWork *work = data;
	g_autofree gchar *place = NULL;

	(void)self;
	if (work->error != NULL) {
		/* Gone (stopped meanwhile): the page of its kind, as the form
		 * said it. */
		if (work->error->domain == AXIS_BOOKS_ERROR && work->error->code == AXIS_BOOKS_ERROR_NOT_FOUND)
			return axis_web_error_respond_link(request, 404, "Not found", "There is no such follow: it may have been "
				"stopped.", path_of(work->kind), page_label(work->kind));
		if (work->error->domain == AXIS_META_ERROR || work->error->domain == AXIS_BOOKS_ERROR) {
			g_autofree gchar *text = g_strdup_printf("Not read: %s%s", work->error->message,
				g_str_has_suffix(work->error->message, ".") ? "" : ".");
			g_autofree gchar *href = follow_href(work->id);

			return axis_web_error_respond_link(request, 503, "Not read", text, href, "Back to the follow");
		}
		return axis_web_internal_error(request, work->error);
	}
	if (work->remove) {
		axis_web_storage_audit(request, "follow %" G_GINT64_FORMAT " removed (%u books removed)", work->id,
			work->count);
		return axis_web_place_redirect(request, path_of(work->kind), "unfollowed", NULL);
	}
	place = follow_href(work->id);
	return axis_web_place_redirect(request, place, "read", NULL);
}

static HtmxResponse *
start_act(
	HtmxRequest *request,
	GHashTable  *params,
	AxisBooks   *self,
	gboolean     remove
){
	gint64 id = number_of(params != NULL ? g_hash_table_lookup(params, "id") : NULL);
	ActWork *work;

	if (id <= 0)
		return axis_web_error_respond(request, 404, "Not found", "There is no such follow.");
	work = g_new0(ActWork, 1);
	work->id = id;
	/* The kind the form says, for an answer when the follow is gone. */
	work->kind = g_strcmp0(htmx_request_get_form_value(request, "kind"), "author") == 0 ? AXIS_BOOKS_FOLLOW_AUTHOR :
		AXIS_BOOKS_FOLLOW_SERIES;
	work->remove = remove;
	work->books = remove && axis_web_storage_form_yes(request, "books");
	work->user = g_strdup(axis_web_request_get_username(request));
	return axis_books_web_dispatch(self, request, act_run, act_done, work, act_work_free);
}

static HtmxResponse *
handle_refresh(HtmxRequest *request, GHashTable *params, gpointer user_data)
{
	return start_act(request, params, user_data, FALSE);
}

static HtmxResponse *
handle_remove(HtmxRequest *request, GHashTable *params, gpointer user_data)
{
	return start_act(request, params, user_data, TRUE);
}

void
axis_books_follows_register(
	AxisBooks *self,
	AxisWeb   *web
){
	axis_web_route_full(web, HTMX_METHOD_GET, AXIS_BOOKS_SERIES_PATH, AXIS_WEB_ROUTE_DEFAULT, handle_series, self);
	axis_web_route_full(web, HTMX_METHOD_GET, AXIS_BOOKS_AUTHORS_PATH, AXIS_WEB_ROUTE_DEFAULT, handle_authors, self);
	axis_web_route_full(web, HTMX_METHOD_GET, AXIS_BOOKS_SERIES_PATH "/follow", AXIS_WEB_ROUTE_ADMIN,
		handle_series_form, self);
	axis_web_route_full(web, HTMX_METHOD_GET, AXIS_BOOKS_AUTHORS_PATH "/follow", AXIS_WEB_ROUTE_ADMIN,
		handle_author_form, self);
	axis_web_route_full(web, HTMX_METHOD_POST, AXIS_BOOKS_SERIES_PATH "/follow", AXIS_WEB_ROUTE_ADMIN,
		handle_follow_series, self);
	axis_web_route_full(web, HTMX_METHOD_POST, AXIS_BOOKS_AUTHORS_PATH "/follow", AXIS_WEB_ROUTE_ADMIN,
		handle_follow_author, self);
	axis_web_route_full(web, HTMX_METHOD_GET, AXIS_BOOKS_FOLLOW_PATH "/:id", AXIS_WEB_ROUTE_DEFAULT,
		handle_follow_page, self);
	axis_web_route_full(web, HTMX_METHOD_POST, "/books/follows/:id/refresh", AXIS_WEB_ROUTE_ADMIN, handle_refresh,
		self);
	axis_web_route_full(web, HTMX_METHOD_POST, "/books/follows/:id/remove", AXIS_WEB_ROUTE_ADMIN, handle_remove, self);
}
