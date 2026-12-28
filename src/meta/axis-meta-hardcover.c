/*
 * axis-meta-hardcover.c - Hardcover as the details provider of books
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */

#include "meta/axis-meta-hardcover.h"

#include <string.h>

#include "meta/axis-meta-book.h"

/* ── The queries ────────────────────────────────────────────────── */

/* Every one a read of the catalogue (read:catalog), one top-level field
 * each (one request of the day's budget each), nested no deeper than three
 * below it (assumption 10). */

#define BRIEF_FIELDS \
	"    id title subtitle release_date release_year compilation is_partial_book canonical_id\n" \
	"    image { url }\n" \
	"    contributions { contribution author { id name } }\n"

static const gchar work_query[] =
	"query Work($id: Int!) {\n"
	"  books_by_pk(id: $id) {\n"
	BRIEF_FIELDS
	"    description\n"
	"    book_series { position details compilation featured series { id name primary_books_count } }\n"
	"    editions(limit: 100) { id isbn_13 isbn_10 asin title edition_format reading_format_id release_date\n"
	"      language { code2 code3 } publisher { name } }\n"
	"  }\n"
	"}";

/* Assumption 9: every field Hardcover searches by default (a book's titles,
 * ISBNs, series and authors' names, its titles weighing most) ... */
static const gchar search_query[] =
	"query Search($q: String!, $page: Int!) {\n"
	"  search(query: $q, query_type: \"Book\", per_page: 20, page: $page) { ids results }\n"
	"}";

/* ... and the authors' names alone, most read first. */
static const gchar author_query[] =
	"query ByAuthor($q: String!, $page: Int!) {\n"
	"  search(query: $q, query_type: \"Book\", fields: \"author_names\", weights: \"1\", typos: \"0\",\n"
	"    sort: \"users_count:desc\", per_page: 20, page: $page) { ids results }\n"
	"}";

static const gchar books_query[] =
	"query Books($ids: [Int!]!) {\n"
	"  books(where: {id: {_in: $ids}}) {\n"
	BRIEF_FIELDS
	"  }\n"
	"}";

static const gchar isbn_query[] =
	"query Isbn($isbn13: String!, $isbn10: String!) {\n"
	"  editions(where: {_or: [{isbn_13: {_eq: $isbn13}}, {isbn_10: {_eq: $isbn10}}]}, limit: 5) { book_id }\n"
	"}";

/* Assumption 13: a series' works, the first at each place the most read. */
static const gchar series_query[] =
	"query Series($id: Int!) {\n"
	"  book_series(where: {series_id: {_eq: $id}, book: {canonical_id: {_is_null: true}}},\n"
	"    order_by: [{position: asc_nulls_last}, {book: {users_count: desc}}], limit: 200) {\n"
	"    position details compilation\n"
	"    series { id name primary_books_count }\n"
	"    book {\n"
	BRIEF_FIELDS
	"    }\n"
	"  }\n"
	"}";

/* Assumption 14: a page of an author's books, the newest first, each with
 * the languages of its most read editions. */
static const gchar author_works_query[] =
	"query AuthorWorks($id: Int!, $offset: Int!) {\n"
	"  contributions(where: {author_id: {_eq: $id}, contributable_type: {_eq: \"Book\"},\n"
	"    book: {canonical_id: {_is_null: true}}}, order_by: {book: {release_date: desc_nulls_first}},\n"
	"    limit: 100, offset: $offset) {\n"
	"    contribution\n"
	"    book {\n"
	BRIEF_FIELDS
	"      editions(limit: 5, order_by: {users_count: desc}) { id language { code2 code3 } }\n"
	"    }\n"
	"  }\n"
	"}";

G_STATIC_ASSERT(AXIS_META_HARDCOVER_SEARCH_PAGE == 20);
G_STATIC_ASSERT(AXIS_META_HARDCOVER_EDITIONS == 100);
G_STATIC_ASSERT(AXIS_META_HARDCOVER_SERIES_WORKS == 200);
G_STATIC_ASSERT(AXIS_META_HARDCOVER_AUTHOR_PAGE == 100);

static gboolean
not_books(
	AxisMetaKind   kind,
	GError       **error
){
	if (kind == AXIS_META_KIND_BOOK)
		return FALSE;
	g_set_error_literal(error, AXIS_META_ERROR, AXIS_META_ERROR_INVALID, "Hardcover knows about books only");
	return TRUE;
}

static gboolean
ask(
	AxisMetaFetch                  *fetch,
	const gchar                    *document,
	const AxisHttpGraphqlVariable  *variables,
	guint                           n_variables,
	GBytes                        **body,
	const gchar                   **data,
	gsize                          *length,
	GError                        **error
){
	if (!axis_meta_fetch_graphql(fetch, document, variables, n_variables, body, error))
		return FALSE;
	*data = g_bytes_get_data(*body, length);
	return TRUE;
}

/*
 * What came of one answer to a question of the kind @question ("search",
 * "find", "title", "series", "page of an author's books"), one line in the
 * log for each answer: one that could not be read is a warning with why;
 * one read with entries left out (@left) is a line of information with how
 * many, why the first was and its Hardcover id, and the works left out are
 * noted on @fetch.  An answer whose books are what a search or a find
 * gives (@books) and that left some out makes the lookup partly read
 * (axis_meta_fetch_note_partly()).  The messages are Axis's own words and
 * the first error's cleaned message, from which the sign-in's query blanked
 * out Axis's tokens, whole or in part, before it was cut
 * (axis_meta_json_graphql_answered()).  Clears @left; returns @ok.
 */
static gboolean
answer_read(
	AxisMetaFetch            *fetch,
	const gchar              *question,
	gboolean                  books,
	gboolean                  ok,
	AxisMetaHardcoverLeftOut *left,
	GError                  **error
){
	static const gchar own[] = AXIS_META_HARDCOVER_LABEL "'s answer cannot be read: ";

	if (!ok && error != NULL && g_error_matches(*error, AXIS_META_ERROR, AXIS_META_ERROR_UNREADABLE)) {
		const gchar *why = (*error)->message;

		if (g_str_has_prefix(why, own))
			why += sizeof(own) - 1;
		g_warning("Hardcover's answer to a %s could not be read: %s", question, why);
	}
	if (ok && left->count > 0) {
		g_autofree gchar *id = left->id > 0 ? g_strdup_printf(" (Hardcover id %" G_GINT64_FORMAT ")", left->id) :
			g_strdup("");

		g_info("Hardcover's answer to a %s was read with %u %s left out; the first%s because %s", question,
			left->count, left->count == 1 ? "entry" : "entries", id, left->why != NULL ? left->why : "of its shape");
		if (left->works > 0)
			axis_meta_fetch_note_left_out(fetch, left->works);
		if (books)
			axis_meta_fetch_note_partly(fetch, left->count, left->why);
	}
	axis_meta_hardcover_left_out_clear(left);
	return ok;
}

/* ── A search ───────────────────────────────────────────────────── */

/* The words as Hardcover is sent them: valid UTF-8, no control characters,
 * within a variable's size. */
static gchar *
query_of(const gchar *text)
{
	gchar *query = g_utf8_make_valid(text, -1);
	guint i;

	if (strlen(query) > AXIS_HTTP_GRAPHQL_MAX_STRING_BYTES) {
		gchar *end = query + AXIS_HTTP_GRAPHQL_MAX_STRING_BYTES;

		/* Cut at a character's start. */
		while (end > query && ((guchar)*end & 0xc0) == 0x80)
			end--;
		*end = '\0';
	}
	for (i = 0; query[i] != '\0'; i++) {
		if ((guchar)query[i] < 0x20 || query[i] == 0x7f)
			query[i] = ' ';
	}
	return query;
}

/* One page of one of the two searches: the ids, and how many books it
 * has (-1: not said). */
static gboolean
search_ids(
	AxisMetaFetch  *fetch,
	const gchar    *document,
	const gchar    *query,
	guint           page,
	GArray        **ids,
	gint64         *found,
	GError        **error
){
	g_autofree gchar *page_text = g_strdup_printf("%u", page);
	g_autoptr(GBytes) body = NULL;
	AxisMetaHardcoverLeftOut left = { 0 };
	AxisHttpGraphqlVariable variables[2];
	const gchar *data = NULL;
	gsize length = 0;

	variables[0].name = "q";
	variables[0].type = AXIS_HTTP_GRAPHQL_STRING;
	variables[0].value = query;
	variables[1].name = "page";
	variables[1].type = AXIS_HTTP_GRAPHQL_INT;
	variables[1].value = page_text;
	return answer_read(fetch, "search", TRUE, ask(fetch, document, variables, 2, &body, &data, &length, error) &&
		axis_meta_hardcover_parse_search(data, length, ids, found, &left, error), &left, error);
}

/*
 * A page of a search, three questions: the books of the words in every
 * field, the books whose authors' names have the words (most read first),
 * and the brief records of both.  The page leads with the work of that
 * title, then the author's works, then the rest (axis-meta-book.c).  A
 * year (the identify flow's, never the Add page's) asks the plain search
 * alone, two questions, and narrows it to works first published then.
 */
static gboolean
hc_search(
	const AxisMetaProviderInfo  *info,
	AxisMetaFetch               *fetch,
	AxisMetaKind                 kind,
	const gchar                 *text,
	gint                         year,
	guint                        page,
	GPtrArray                  **results,
	GError                     **error
){
	g_autofree gchar *query = NULL;
	g_autoptr(GBytes) brief = NULL;
	g_autoptr(GArray) by_title = NULL;
	g_autoptr(GArray) by_author = NULL;
	g_autoptr(GArray) all = NULL;
	AxisMetaHardcoverLeftOut left = { 0 };
	GPtrArray *title_works = NULL;
	GPtrArray *author_works = NULL;
	gint64 title_found = -1;
	gint64 author_found = -1;
	gint64 total;
	GString *list;
	const gchar *data = NULL;
	gsize length = 0;
	AxisHttpGraphqlVariable variable;
	guint i;
	guint j;

	*results = NULL;
	if (not_books(kind, error))
		return FALSE;
	page = MAX(page, 1);
	query = query_of(text);
	if (!search_ids(fetch, search_query, query, page, &by_title, &title_found, error))
		return FALSE;
	if (year == 0 && !search_ids(fetch, author_query, query, page, &by_author, &author_found, error))
		return FALSE;
	all = g_array_new(FALSE, FALSE, sizeof(gint64));
	for (i = 0; i < 2; i++) {
		GArray *ids = i == 0 ? by_author : by_title;

		for (j = 0; ids != NULL && j < ids->len && all->len < AXIS_HTTP_GRAPHQL_MAX_LIST_ITEMS; j++) {
			gint64 id = g_array_index(ids, gint64, j);
			gboolean twice = FALSE;
			guint k;

			for (k = 0; k < all->len && !twice; k++)
				twice = g_array_index(all, gint64, k) == id;
			if (!twice)
				g_array_append_val(all, id);
		}
	}
	/* A page after this one: either search has more than the pages up to
	 * here; the count shown is the larger. */
	total = MAX(title_found, author_found);
	axis_meta_fetch_set_found(fetch, total, (title_found > (gint64)page * AXIS_META_HARDCOVER_SEARCH_PAGE) ||
		(author_found > (gint64)page * AXIS_META_HARDCOVER_SEARCH_PAGE) ||
		(title_found < 0 && by_title->len >= AXIS_META_HARDCOVER_SEARCH_PAGE));
	if (all->len == 0) {
		*results = g_ptr_array_new_with_free_func((GDestroyNotify)axis_meta_title_free);
		return TRUE;
	}
	list = g_string_new(NULL);
	for (i = 0; i < all->len; i++)
		g_string_append_printf(list, "%s%" G_GINT64_FORMAT, i > 0 ? "," : "", g_array_index(all, gint64, i));
	variable.name = "ids";
	variable.type = AXIS_HTTP_GRAPHQL_INT_LIST;
	variable.value = list->str;
	/* One answer, read for each search in its order (what it left out is
	 * noted once). */
	if (!answer_read(fetch, "search", TRUE, ask(fetch, books_query, &variable, 1, &brief, &data, &length, error) &&
	        axis_meta_hardcover_parse_books(data, length, by_title, &title_works, &left, error) &&
	        (by_author == NULL || axis_meta_hardcover_parse_books(data, length, by_author, &author_works, NULL,
	        error)), &left, error)) {
		g_string_free(list, TRUE);
		g_clear_pointer(&title_works, g_ptr_array_unref);
		return FALSE;
	}
	g_string_free(list, TRUE);
	*results = axis_meta_book_merge_search(text, title_works, author_works);
	/* A year narrows the results to works first published then. */
	if (year != 0) {
		for (i = (*results)->len; i > 0; i--) {
			const AxisMetaTitle *title = g_ptr_array_index(*results, i - 1);

			if (title->year != 0 && title->year != year)
				g_ptr_array_remove_index(*results, i - 1);
		}
	}
	return TRUE;
}

/* ── A work ─────────────────────────────────────────────────────── */

static gboolean
work(
	AxisMetaFetch   *fetch,
	const gchar     *question,
	const gchar     *id,
	AxisMetaTitle  **title,
	gint64          *canonical,
	GError         **error
){
	g_autoptr(GBytes) body = NULL;
	AxisMetaHardcoverLeftOut left = { 0 };
	AxisHttpGraphqlVariable variable;
	const gchar *data = NULL;
	gsize length = 0;

	*title = NULL;
	*canonical = 0;
	if (!axis_meta_hardcover_id_valid(id)) {
		g_set_error_literal(error, AXIS_META_ERROR, AXIS_META_ERROR_INVALID, "that is not a book of Hardcover's");
		return FALSE;
	}
	variable.name = "id";
	variable.type = AXIS_HTTP_GRAPHQL_INT;
	variable.value = id;
	return answer_read(fetch, question, FALSE, ask(fetch, work_query, &variable, 1, &body, &data, &length, error) &&
		axis_meta_hardcover_parse_work(data, length, id, title, canonical, &left, error), &left, error);
}

static gboolean
hc_title(
	const AxisMetaProviderInfo  *info,
	AxisMetaFetch               *fetch,
	AxisMetaKind                 kind,
	const gchar                 *id,
	AxisMetaTitle              **title,
	GError                     **error
){
	gint64 canonical = 0;

	*title = NULL;
	if (not_books(kind, error))
		return FALSE;
	/* The work asked for, even when Hardcover merged it into another: the
	 * layer stores what was asked for (a search leaves such a work out). */
	return work(fetch, "title", id, title, &canonical, error);
}

/* An edition by its ISBN: the work it belongs to (the one it was merged
 * into, once), with the edition among its editions.  An ISBN Hardcover does
 * not know finds nothing. */
static gboolean
hc_find(
	const AxisMetaProviderInfo  *info,
	AxisMetaFetch               *fetch,
	AxisMetaKind                 kind,
	const gchar                 *scheme,
	const gchar                 *value,
	GPtrArray                  **results,
	GError                     **error
){
	g_autoptr(GPtrArray) out = g_ptr_array_new_with_free_func((GDestroyNotify)axis_meta_title_free);
	g_autoptr(AxisMetaTitle) title = NULL;
	g_autoptr(GBytes) body = NULL;
	g_autofree gchar *isbn10 = NULL;
	g_autofree gchar *id = NULL;
	AxisMetaHardcoverLeftOut left = { 0 };
	AxisHttpGraphqlVariable variables[2];
	const gchar *data = NULL;
	gsize length = 0;
	gint64 book_id = 0;
	gint64 canonical = 0;
	guint i;

	*results = NULL;
	if (not_books(kind, error))
		return FALSE;
	if (strcmp(scheme, AXIS_META_ISBN_SCHEME) != 0 || !axis_meta_isbn13_valid(value)) {
		g_set_error(error, AXIS_META_ERROR, AXIS_META_ERROR_INVALID, "Hardcover cannot look a book up by a %s "
			"identifier", scheme);
		return FALSE;
	}
	isbn10 = axis_meta_isbn10_of(value);
	variables[0].name = "isbn13";
	variables[0].type = AXIS_HTTP_GRAPHQL_STRING;
	variables[0].value = value;
	variables[1].name = "isbn10";
	variables[1].type = AXIS_HTTP_GRAPHQL_STRING;
	/* An ISBN of 979 has no ISBN-10: the second test matches nothing. */
	variables[1].value = isbn10 != NULL ? isbn10 : value;
	if (!answer_read(fetch, "find", TRUE, ask(fetch, isbn_query, variables, 2, &body, &data, &length, error) &&
	        axis_meta_hardcover_parse_isbn(data, length, &book_id, &left, error), &left, error))
		return FALSE;
	if (book_id == 0) {
		*results = g_steal_pointer(&out);
		return TRUE;
	}
	id = g_strdup_printf("%" G_GINT64_FORMAT, book_id);
	if (!work(fetch, "find", id, &title, &canonical, error))
		return FALSE;
	if (canonical != 0) {
		g_autofree gchar *other = g_strdup_printf("%" G_GINT64_FORMAT, canonical);
		gint64 again = 0;

		g_clear_pointer(&title, axis_meta_title_free);
		if (!work(fetch, "find", other, &title, &again, error))
			return FALSE;
	}
	for (i = 0; i < title->book->editions->len; i++) {
		const AxisMetaBookEdition *edition = g_ptr_array_index(title->book->editions, i);

		if (g_strcmp0(edition->isbn13, value) == 0)
			break;
	}
	if (i == title->book->editions->len) {
		AxisMetaBookEdition *edition = g_new0(AxisMetaBookEdition, 1);

		if (title->book->editions->len >= AXIS_META_BOOK_MAX_EDITIONS)
			g_ptr_array_remove_index(title->book->editions, title->book->editions->len - 1);
		edition->isbn13 = g_strdup(value);
		edition->isbn10 = axis_meta_isbn10_of(value);
		g_ptr_array_add(title->book->editions, edition);
	}
	g_ptr_array_add(out, g_steal_pointer(&title));
	*results = g_steal_pointer(&out);
	return TRUE;
}

/* ── A series' works, and an author's (stages 4 and 5) ───────────── */

static gboolean
hc_series_works(
	const AxisMetaProviderInfo  *info,
	AxisMetaFetch               *fetch,
	const gchar                 *key,
	AxisMetaSeriesList         **list,
	GError                     **error
){
	g_autoptr(GBytes) body = NULL;
	AxisMetaHardcoverLeftOut left = { 0 };
	AxisHttpGraphqlVariable variable;
	const gchar *data = NULL;
	gsize length = 0;

	*list = NULL;
	if (!axis_meta_hardcover_id_valid(key)) {
		g_set_error_literal(error, AXIS_META_ERROR, AXIS_META_ERROR_INVALID, "that is not a series of Hardcover's");
		return FALSE;
	}
	variable.name = "id";
	variable.type = AXIS_HTTP_GRAPHQL_INT;
	variable.value = key;
	return answer_read(fetch, "series", FALSE, ask(fetch, series_query, &variable, 1, &body, &data, &length, error) &&
		axis_meta_hardcover_parse_series(data, length, key, list, &left, error), &left, error);
}

static gboolean
hc_author_works(
	const AxisMetaProviderInfo  *info,
	AxisMetaFetch               *fetch,
	const gchar                 *key,
	guint                        page,
	GPtrArray                  **titles,
	gboolean                    *more,
	GError                     **error
){
	g_autoptr(GBytes) body = NULL;
	g_autofree gchar *offset = NULL;
	AxisMetaHardcoverLeftOut left = { 0 };
	AxisHttpGraphqlVariable variables[2];
	const gchar *data = NULL;
	gsize length = 0;
	guint entries = 0;

	*titles = NULL;
	*more = FALSE;
	if (!axis_meta_hardcover_id_valid(key) || page < 1 || page > AXIS_META_HARDCOVER_AUTHOR_PAGES) {
		g_set_error_literal(error, AXIS_META_ERROR, AXIS_META_ERROR_INVALID, "that is not a page of an author's "
			"books at Hardcover");
		return FALSE;
	}
	offset = g_strdup_printf("%u", (page - 1) * AXIS_META_HARDCOVER_AUTHOR_PAGE);
	variables[0].name = "id";
	variables[0].type = AXIS_HTTP_GRAPHQL_INT;
	variables[0].value = key;
	variables[1].name = "offset";
	variables[1].type = AXIS_HTTP_GRAPHQL_INT;
	variables[1].value = offset;
	if (!answer_read(fetch, "page of an author's books", FALSE, ask(fetch, author_works_query, variables, 2, &body, &data,
	        &length, error) && axis_meta_hardcover_parse_author_works(data, length, titles, &entries, &left, error),
	        &left, error))
		return FALSE;
	/* A full page may have more after it, the last page Axis reads too:
	 * the caller then knows the list was cut. */
	*more = entries >= AXIS_META_HARDCOVER_AUTHOR_PAGE;
	return TRUE;
}

/* Assumption 12: the reference is the cover's path on the image host,
 * the same for every size (Axis makes its own smaller copies). */
static gchar *
hc_image_path(
	const AxisMetaProviderInfo *info,
	const gchar                *ref,
	AxisMetaArtSize             size
){
	return axis_meta_image_ref_valid(ref) ? g_strdup(ref) : NULL;
}

/* ── The provider ───────────────────────────────────────────────── */

static const AxisMetaSigninInfo hardcover_signin = {
	AXIS_META_HARDCOVER_CLIENT_SETTING,
	AXIS_BOOKS_HARDCOVER_CLIENT_ID,
	AXIS_META_HARDCOVER_SCOPE,
	AXIS_META_HARDCOVER_LINK,
	AXIS_META_HARDCOVER_LINK_HOST,
	AXIS_META_HARDCOVER_ACCOUNT_URL,
	AXIS_META_HARDCOVER_DAY_BUDGET,
	AXIS_META_HARDCOVER_SLOW_DOWN_S
};

static const AxisMetaProviderInfo hardcover_info = {
	AXIS_META_HARDCOVER_NAME,
	AXIS_META_HARDCOVER_LABEL,
	AXIS_META_KIND_BIT(AXIS_META_KIND_BOOK),
	AXIS_META_HARDCOVER_ATTRIBUTION,
	AXIS_META_HARDCOVER_API_ORIGIN,
	AXIS_META_HARDCOVER_IMAGE_ORIGIN,
	AXIS_META_HARDCOVER_RATE,
	AXIS_META_HARDCOVER_BURST,
	/* No key: a sign-in. */
	NULL,
	NULL,
	NULL,
	hc_search,
	hc_title,
	NULL,
	hc_find,
	hc_image_path,
	NULL,
	0,
	NULL,
	NULL,
	/* No lists, no genres. */
	NULL,
	NULL,
	0,
	0,
	FALSE,
	AXIS_META_HARDCOVER_ATTRIBUTION_URL,
	NULL,
	NULL,
	NULL,
	NULL,
	NULL,
	NULL,
	NULL,
	0,
	&hardcover_signin,
	hc_series_works,
	hc_author_works,
	/* (Its question asks for "users_count:desc".) */
	TRUE,
	/* Not a provider of music; its own contact rule, its rate setting's
	 * maximum and the layer's limit of an answer. */
	NULL,
	NULL,
	FALSE,
	0.0,
	0,
	FALSE,
	FALSE
};

const AxisMetaProviderInfo *
axis_meta_hardcover_get_info(void)
{
	return &hardcover_info;
}
