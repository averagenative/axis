/*
 * axis-meta-hardcover-parse.c - Hardcover's GraphQL answers read into the
 * model, strictly
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */

#include "meta/axis-meta-hardcover-parse.h"

#include <string.h>

#include "meta/axis-meta-book.h"
#include "meta/axis-meta-hardcover-assumed.h"
#include "meta/axis-meta-json.h"

#define LABEL AXIS_META_HARDCOVER_LABEL

/* The most entries of a list that are looked at. */
#define MAX_ENTRIES 500

static gboolean
unreadable(
	GError      **error,
	const gchar  *why
){
	return axis_meta_json_unreadable(LABEL, error, why);
}

gboolean
axis_meta_hardcover_id_valid(const gchar *id)
{
	gsize n;
	gsize i;

	if (id == NULL || id[0] == '0')
		return FALSE;
	n = strlen(id);
	if (n < 1 || n > 12)
		return FALSE;
	for (i = 0; i < n; i++) {
		if (!g_ascii_isdigit(id[i]))
			return FALSE;
	}
	return TRUE;
}

/* ── Shapes ─────────────────────────────────────────────────────── */

typedef enum
{
	T_ID,		/* a whole number, 1 and up */
	T_INT,		/* a whole number */
	T_NUMBER,	/* any finite number */
	T_STRING,
	T_BOOL,
	T_OBJECT,
	T_LIST
} Type;

/* The member @name of @object, which must be there with @type (or null when
 * @nullable): *@value is it (%NULL for null).  %FALSE when it is missing or
 * of another type. */
static gboolean
member(
	const AxisJsonNode  *object,
	const gchar         *name,
	Type                 type,
	gboolean             nullable,
	const AxisJsonNode **value
){
	const AxisJsonNode *node = axis_json_member(object, name);
	AxisJsonType is;
	gint64 whole = 0;
	gdouble number = 0;

	*value = NULL;
	if (node == NULL)
		return FALSE;
	is = axis_json_type(node);
	if (is == AXIS_JSON_NULL)
		return nullable;
	switch (type) {
	case T_ID:
		if (is != AXIS_JSON_NUMBER || !axis_json_get_integer(node, 1, G_GINT64_CONSTANT(999999999999), &whole))
			return FALSE;
		break;
	case T_INT:
		if (is != AXIS_JSON_NUMBER || !axis_json_get_integer(node, G_MININT64 / 2, G_MAXINT64 / 2, &whole))
			return FALSE;
		break;
	case T_NUMBER:
		if (is != AXIS_JSON_NUMBER || !axis_json_get_double(node, -1e15, 1e15, &number))
			return FALSE;
		break;
	case T_STRING:
		if (is != AXIS_JSON_STRING)
			return FALSE;
		break;
	case T_BOOL:
		if (is != AXIS_JSON_BOOLEAN)
			return FALSE;
		break;
	case T_OBJECT:
		if (is != AXIS_JSON_OBJECT)
			return FALSE;
		break;
	case T_LIST:
		if (is != AXIS_JSON_ARRAY)
			return FALSE;
		break;
	}
	*value = node;
	return TRUE;
}

typedef struct
{
	const gchar *name;
	Type         type;
	gboolean     nullable;
} Field;

/* Whether @object is an object with every one of @fields. */
static gboolean
shaped(
	const AxisJsonNode *object,
	const Field        *fields,
	guint               n_fields
){
	const AxisJsonNode *value;
	guint i;

	if (axis_json_type(object) != AXIS_JSON_OBJECT)
		return FALSE;
	for (i = 0; i < n_fields; i++) {
		if (!member(object, fields[i].name, fields[i].type, fields[i].nullable, &value))
			return FALSE;
	}
	return TRUE;
}

static gint64
id_of(const AxisJsonNode *node)
{
	gint64 value = 0;

	axis_json_get_integer(node, 1, G_GINT64_CONSTANT(999999999999), &value);
	return value;
}

static gchar *
id_text(const AxisJsonNode *node)
{
	return g_strdup_printf("%" G_GINT64_FORMAT, id_of(node));
}

/* The answer's "data": an object; an answer with "errors" is a question
 * Hardcover did not take, whatever else it holds. */
static const AxisJsonNode *
data_of(
	AxisJsonDoc  *doc,
	GError      **error
){
	const AxisJsonNode *root = axis_json_doc_get_root(doc);
	const AxisJsonNode *data;

	if (axis_json_member(root, "errors") != NULL) {
		unreadable(error, "it says the question has errors");
		return NULL;
	}
	data = axis_json_member(root, "data");
	if (axis_json_type(data) != AXIS_JSON_OBJECT) {
		unreadable(error, "it has no data");
		return NULL;
	}
	return data;
}

/* ── A work ─────────────────────────────────────────────────────── */

static const Field work_fields[] = {
	{ "id", T_ID, FALSE },
	{ "title", T_STRING, TRUE },
	{ "subtitle", T_STRING, TRUE },
	{ "release_date", T_STRING, TRUE },
	{ "release_year", T_INT, TRUE },
	{ "compilation", T_BOOL, FALSE },
	{ "is_partial_book", T_BOOL, TRUE },
	{ "canonical_id", T_ID, TRUE },
	{ "contributions", T_LIST, FALSE },
	{ "image", T_OBJECT, TRUE },
};

static const Field image_fields[] = {
	{ "url", T_STRING, TRUE },
};

static const Field detail_fields[] = {
	{ "description", T_STRING, TRUE },
	{ "book_series", T_LIST, FALSE },
	{ "editions", T_LIST, FALSE },
};

static const Field contribution_fields[] = {
	{ "contribution", T_STRING, TRUE },
	{ "author", T_OBJECT, TRUE },
};

static const Field author_fields[] = {
	{ "id", T_ID, FALSE },
	{ "name", T_STRING, TRUE },
};

static const Field place_fields[] = {
	{ "position", T_NUMBER, TRUE },
	{ "details", T_STRING, TRUE },
	{ "compilation", T_BOOL, TRUE },
	{ "featured", T_BOOL, TRUE },
	{ "series", T_OBJECT, TRUE },
};

static const Field series_fields[] = {
	{ "id", T_ID, FALSE },
	{ "name", T_STRING, TRUE },
	{ "primary_books_count", T_INT, TRUE },
};

static const Field edition_fields[] = {
	{ "id", T_ID, FALSE },
	{ "isbn_13", T_STRING, TRUE },
	{ "isbn_10", T_STRING, TRUE },
	{ "asin", T_STRING, TRUE },
	{ "title", T_STRING, TRUE },
	{ "edition_format", T_STRING, TRUE },
	{ "reading_format_id", T_INT, TRUE },
	{ "release_date", T_STRING, TRUE },
	{ "language", T_OBJECT, TRUE },
	{ "publisher", T_OBJECT, TRUE },
};

static const Field language_fields[] = {
	{ "code2", T_STRING, TRUE },
	{ "code3", T_STRING, TRUE },
};

static const Field publisher_fields[] = {
	{ "name", T_STRING, TRUE },
};

/* Every element of @list an object with @fields (and, for each one with
 * nested objects, theirs). */
static gboolean
all_shaped(
	const AxisJsonNode *list,
	const Field        *fields,
	guint               n_fields,
	const gchar        *nested,
	const Field        *nested_fields,
	guint               n_nested
){
	guint i;

	for (i = 0; i < axis_json_length(list) && i < MAX_ENTRIES; i++) {
		const AxisJsonNode *entry = axis_json_element(list, i);
		const AxisJsonNode *inner = NULL;

		if (!shaped(entry, fields, n_fields))
			return FALSE;
		if (nested != NULL && member(entry, nested, T_OBJECT, TRUE, &inner) && inner != NULL &&
		    !shaped(inner, nested_fields, n_nested))
			return FALSE;
	}
	return TRUE;
}

static gboolean
work_shaped(
	const AxisJsonNode *book,
	gboolean            detail
){
	const AxisJsonNode *list = NULL;
	const AxisJsonNode *image = NULL;
	guint i;

	if (!shaped(book, work_fields, G_N_ELEMENTS(work_fields)))
		return FALSE;
	member(book, "image", T_OBJECT, TRUE, &image);
	if (image != NULL && !shaped(image, image_fields, G_N_ELEMENTS(image_fields)))
		return FALSE;
	member(book, "contributions", T_LIST, FALSE, &list);
	if (!all_shaped(list, contribution_fields, G_N_ELEMENTS(contribution_fields), "author", author_fields,
	        G_N_ELEMENTS(author_fields)))
		return FALSE;
	if (!detail)
		return TRUE;
	if (!shaped(book, detail_fields, G_N_ELEMENTS(detail_fields)))
		return FALSE;
	member(book, "book_series", T_LIST, FALSE, &list);
	if (!all_shaped(list, place_fields, G_N_ELEMENTS(place_fields), "series", series_fields,
	        G_N_ELEMENTS(series_fields)))
		return FALSE;
	member(book, "editions", T_LIST, FALSE, &list);
	if (!all_shaped(list, edition_fields, G_N_ELEMENTS(edition_fields), "language", language_fields,
	        G_N_ELEMENTS(language_fields)))
		return FALSE;
	for (i = 0; i < axis_json_length(list) && i < MAX_ENTRIES; i++) {
		const AxisJsonNode *publisher = NULL;

		member(axis_json_element(list, i), "publisher", T_OBJECT, TRUE, &publisher);
		if (publisher != NULL && !shaped(publisher, publisher_fields, G_N_ELEMENTS(publisher_fields)))
			return FALSE;
	}
	return TRUE;
}

/* Assumption 10: the roles Axis tells apart. */
static const gchar *
role_of(const gchar *contribution)
{
	static const struct
	{
		const gchar *said;
		const gchar *role;
	} roles[] = {
		{ "author", "author" },
		{ "editor", "editor" },
		{ "translator", "translator" },
		{ "illustrator", "illustrator" },
	};
	guint i;

	if (contribution == NULL || contribution[0] == '\0')
		return "author";
	for (i = 0; i < G_N_ELEMENTS(roles); i++) {
		if (g_ascii_strcasecmp(contribution, roles[i].said) == 0)
			return roles[i].role;
	}
	return "contributor";
}

static void
add_credits(
	AxisMetaTitle      *title,
	const AxisJsonNode *list
){
	guint i;

	for (i = 0; i < axis_json_length(list) && i < MAX_ENTRIES; i++) {
		const AxisJsonNode *entry = axis_json_element(list, i);
		const AxisJsonNode *author = axis_json_member(entry, "author");
		const gchar *role = role_of(axis_json_string(axis_json_member(entry, "contribution")));
		g_autofree gchar *key = NULL;
		gboolean twice = FALSE;
		guint j;

		if (axis_json_type(author) != AXIS_JSON_OBJECT)
			continue;
		if (title->book->credits != NULL && title->book->credits->len >= AXIS_META_BOOK_MAX_CREDITS)
			break;
		key = id_text(axis_json_member(author, "id"));
		for (j = 0; title->book->credits != NULL && j < title->book->credits->len && !twice; j++) {
			const AxisMetaBookCredit *other = g_ptr_array_index(title->book->credits, j);

			twice = g_strcmp0(other->key, key) == 0 && g_strcmp0(other->role, role) == 0;
		}
		if (!twice)
			axis_meta_book_add_credit(title->book, key, axis_json_string(axis_json_member(author, "name")), role);
	}
}

/* A date "YYYY-MM-DD" that is a real one, or %NULL. */
static gchar *
day_of(const AxisJsonNode *node)
{
	const gchar *text = axis_json_string(node);

	if (text == NULL || strlen(text) != 10 || !axis_meta_date_valid(text))
		return NULL;
	return g_strdup(text);
}

static void
set_date(
	AxisMetaTitle      *title,
	const AxisJsonNode *book
){
	g_autofree gchar *day = day_of(axis_json_member(book, "release_date"));
	gint64 year = 0;

	if (day != NULL) {
		title->release_date = g_steal_pointer(&day);
		title->year = axis_meta_json_year_of(title->release_date);
		title->book->precision = AXIS_META_DATE_DAY;
		return;
	}
	if (axis_json_get_integer(axis_json_member(book, "release_year"), AXIS_META_YEAR_MIN, AXIS_META_YEAR_MAX, &year) &&
	    axis_meta_year_valid(year)) {
		title->year = (gint)year;
		title->release_date = g_strdup_printf("%04d-01-01", (gint)year);
		title->book->precision = AXIS_META_DATE_YEAR;
	}
}

/* A place as stored: the details when they are one ("1-3"), else the
 * number. */
static gchar *
position_of(const AxisJsonNode *place)
{
	const gchar *details = axis_json_string(axis_json_member(place, "details"));
	gdouble number = 0;

	if (details != NULL && axis_meta_book_position_valid(details))
		return g_strdup(details);
	if (!axis_json_get_double(axis_json_member(place, "position"), 0, AXIS_META_BOOK_MAX_POSITION, &number))
		return NULL;
	return axis_meta_book_position_of(number);
}

static void
add_series(
	AxisMetaTitle      *title,
	const AxisJsonNode *list
){
	AxisMetaBook *book = title->book;
	guint i;

	for (i = 0; i < axis_json_length(list) && i < MAX_ENTRIES; i++) {
		const AxisJsonNode *place = axis_json_element(list, i);
		const AxisJsonNode *series = axis_json_member(place, "series");
		gboolean compilation = FALSE;
		AxisMetaBookSeries *entry;
		g_autofree gchar *key = NULL;
		g_autofree gchar *name = NULL;
		gint64 works = -1;
		gboolean twice = FALSE;
		guint j;

		if (axis_json_type(series) != AXIS_JSON_OBJECT)
			continue;
		if (book->series != NULL && book->series->len >= AXIS_META_BOOK_MAX_SERIES)
			break;
		key = id_text(axis_json_member(series, "id"));
		name = axis_meta_json_text(series, "name", AXIS_META_TITLE_MAX_CHARS);
		if (name == NULL)
			continue;
		for (j = 0; book->series != NULL && j < book->series->len && !twice; j++)
			twice = g_strcmp0(((AxisMetaBookSeries *)g_ptr_array_index(book->series, j))->key, key) == 0;
		if (twice)
			continue;
		if (!axis_json_get_integer(axis_json_member(series, "primary_books_count"), 0, 100000, &works))
			works = -1;
		axis_json_get_boolean(axis_json_member(place, "compilation"), &compilation);
		entry = g_new0(AxisMetaBookSeries, 1);
		entry->key = g_steal_pointer(&key);
		entry->name = g_steal_pointer(&name);
		entry->works = (gint)works;
		entry->position = position_of(place);
		entry->main = entry->position != NULL && axis_meta_book_position_whole(entry->position) && !compilation &&
			!book->compilation && !book->partial;
		if (book->series == NULL)
			book->series = g_ptr_array_new_with_free_func((GDestroyNotify)axis_meta_book_series_free);
		g_ptr_array_add(book->series, entry);
	}
}

/* Assumption 11. */
static const gchar *
format_of(const AxisJsonNode *node)
{
	gint64 id = 0;

	if (!axis_json_get_integer(node, 1, 100, &id))
		return NULL;
	switch (id) {
	case AXIS_META_HARDCOVER_FORMAT_PRINT:
	case AXIS_META_HARDCOVER_FORMAT_BOTH:
		return "print";
	case AXIS_META_HARDCOVER_FORMAT_AUDIO:
		return "audio";
	case AXIS_META_HARDCOVER_FORMAT_EBOOK:
		return "ebook";
	default:
		return NULL;
	}
}

static gchar *
asin_of(const AxisJsonNode *node)
{
	const gchar *text = axis_json_string(node);
	guint i;

	if (text == NULL || strlen(text) != 10)
		return NULL;
	for (i = 0; i < 10; i++) {
		if (!g_ascii_isdigit(text[i]) && !g_ascii_isupper(text[i]))
			return NULL;
	}
	return g_strdup(text);
}

static gchar *
language_of(const AxisJsonNode *language)
{
	const gchar *code3 = axis_json_string(axis_json_member(language, "code3"));
	const gchar *code2 = axis_json_string(axis_json_member(language, "code2"));

	if (code3 != NULL && strlen(code3) == 3 && axis_meta_language_valid(code3))
		return g_strdup(code3);
	if (code2 != NULL && strlen(code2) == 2 && axis_meta_language_valid(code2))
		return g_strdup(code2);
	return NULL;
}

static void
add_editions(
	AxisMetaTitle      *title,
	const AxisJsonNode *list
){
	AxisMetaBook *book = title->book;
	guint i;

	book->editions = g_ptr_array_new_with_free_func((GDestroyNotify)axis_meta_book_edition_free);
	for (i = 0; i < axis_json_length(list) && i < MAX_ENTRIES && book->editions->len < AXIS_META_BOOK_MAX_EDITIONS;
	     i++) {
		const AxisJsonNode *entry = axis_json_element(list, i);
		AxisMetaBookEdition *edition = g_new0(AxisMetaBookEdition, 1);
		gboolean twice = FALSE;
		guint j;

		edition->key = id_text(axis_json_member(entry, "id"));
		edition->isbn13 = axis_meta_isbn13_of(axis_json_string(axis_json_member(entry, "isbn_13")));
		if (edition->isbn13 == NULL)
			edition->isbn13 = axis_meta_isbn13_of(axis_json_string(axis_json_member(entry, "isbn_10")));
		edition->isbn10 = edition->isbn13 != NULL ? axis_meta_isbn10_of(edition->isbn13) : NULL;
		edition->asin = asin_of(axis_json_member(entry, "asin"));
		edition->title = axis_meta_json_text(entry, "title", AXIS_META_TITLE_MAX_CHARS);
		edition->format = g_strdup(format_of(axis_json_member(entry, "reading_format_id")));
		edition->language = language_of(axis_json_member(entry, "language"));
		edition->publisher = axis_meta_json_text(axis_json_member(entry, "publisher"), "name",
			AXIS_META_NAME_MAX_CHARS);
		edition->date = day_of(axis_json_member(entry, "release_date"));
		edition->precision = edition->date != NULL ? AXIS_META_DATE_DAY : AXIS_META_DATE_UNKNOWN;
		for (j = 0; j < book->editions->len && !twice; j++) {
			const AxisMetaBookEdition *other = g_ptr_array_index(book->editions, j);

			twice = strcmp(other->key, edition->key) == 0 ||
				(edition->isbn13 != NULL && g_strcmp0(other->isbn13, edition->isbn13) == 0);
		}
		if (twice) {
			axis_meta_book_edition_free(edition);
			continue;
		}
		g_ptr_array_add(book->editions, edition);
	}
}

/* Assumption 12. */
gchar *
axis_meta_hardcover_image_ref(const gchar *url)
{
	g_autoptr(GUri) uri = NULL;
	const gchar *host;
	const gchar *path;
	const gchar *raw;

	if (url == NULL || strlen(url) > 300 || g_ascii_strncasecmp(url, "https://", 8) != 0)
		return NULL;
	/* The path as written: the parser takes out "." and ".." segments,
	 * and a path that is not the one written is not read. */
	raw = strchr(url + 8, '/');
	uri = g_uri_parse(url, G_URI_FLAGS_ENCODED, NULL);
	if (uri == NULL || g_strcmp0(g_uri_get_scheme(uri), "https") != 0 || g_uri_get_userinfo(uri) != NULL ||
	    g_uri_get_port(uri) != -1 || g_uri_get_query(uri) != NULL || g_uri_get_fragment(uri) != NULL)
		return NULL;
	host = g_uri_get_host(uri);
	path = g_uri_get_path(uri);
	if (host == NULL || g_ascii_strcasecmp(host, AXIS_META_HARDCOVER_IMAGE_HOST) != 0 || raw == NULL ||
	    g_strcmp0(raw, path) != 0 || !axis_meta_image_ref_valid(path))
		return NULL;
	return g_strdup(path);
}

/* A work as a title: in full (@detail), or brief. */
static AxisMetaTitle *
work_of(
	const AxisJsonNode *book,
	gboolean            detail
){
	AxisMetaTitle *title = axis_meta_title_new(AXIS_META_KIND_BOOK);
	gboolean partial = FALSE;

	title->provider = g_strdup(AXIS_META_HARDCOVER_NAME);
	title->provider_id = id_text(axis_json_member(book, "id"));
	axis_meta_title_add_id(title, AXIS_META_HARDCOVER_NAME, title->provider_id);
	title->detail = detail;
	/* Hardcover has no adult mark that read:catalog reads: "not marked". */
	title->adult_known = TRUE;
	title->book = axis_meta_book_new();
	title->title = axis_meta_json_text(book, "title", AXIS_META_TITLE_MAX_CHARS);
	title->book->subtitle = axis_meta_json_text(book, "subtitle", AXIS_META_TITLE_MAX_CHARS);
	axis_json_get_boolean(axis_json_member(book, "compilation"), &title->book->compilation);
	axis_json_get_boolean(axis_json_member(book, "is_partial_book"), &partial);
	title->book->partial = partial;
	set_date(title, book);
	title->poster_ref = axis_meta_hardcover_image_ref(axis_json_string(axis_json_member(axis_json_member(book,
		"image"), "url")));
	add_credits(title, axis_json_member(book, "contributions"));
	if (detail) {
		title->overview = axis_meta_json_text(book, "description", AXIS_META_OVERVIEW_MAX_CHARS);
		add_series(title, axis_json_member(book, "book_series"));
		add_editions(title, axis_json_member(book, "editions"));
	}
	return title;
}

static gint64
canonical_of(const AxisJsonNode *book)
{
	const AxisJsonNode *canonical = axis_json_member(book, "canonical_id");

	return axis_json_type(canonical) == AXIS_JSON_NUMBER ? id_of(canonical) : 0;
}

gboolean
axis_meta_hardcover_parse_work(
	const gchar    *text,
	gsize           length,
	const gchar    *id,
	AxisMetaTitle **title_out,
	gint64         *canonical,
	GError        **error
){
	g_autoptr(AxisJsonDoc) doc = axis_meta_json_parse(LABEL, text, length, error);
	g_autoptr(AxisMetaTitle) title = NULL;
	g_autofree gchar *problem = NULL;
	g_autofree gchar *got = NULL;
	const AxisJsonNode *data;
	const AxisJsonNode *book;

	*title_out = NULL;
	*canonical = 0;
	if (doc == NULL || (data = data_of(doc, error)) == NULL)
		return FALSE;
	book = axis_json_member(data, "books_by_pk");
	if (book == NULL)
		return unreadable(error, "it has no book");
	if (axis_json_type(book) == AXIS_JSON_NULL) {
		g_set_error(error, AXIS_META_ERROR, AXIS_META_ERROR_NOT_FOUND, "%s has no such book", LABEL);
		return FALSE;
	}
	if (!work_shaped(book, TRUE))
		return unreadable(error, "the book is not of the shape Axis reads");
	got = id_text(axis_json_member(book, "id"));
	if (g_strcmp0(got, id) != 0)
		return unreadable(error, "it is not the book that was asked for");
	*canonical = canonical_of(book);
	if (*canonical == id_of(axis_json_member(book, "id")))
		*canonical = 0;
	title = work_of(book, TRUE);
	if (title->title == NULL)
		return unreadable(error, "the book has no title");
	if (!axis_meta_title_check(title, AXIS_META_HARDCOVER_NAME, &problem))
		return unreadable(error, problem);
	*title_out = g_steal_pointer(&title);
	return TRUE;
}

/* ── A search ───────────────────────────────────────────────────── */

gboolean
axis_meta_hardcover_parse_search(
	const gchar  *text,
	gsize         length,
	GArray      **ids_out,
	gint64       *found,
	GError      **error
){
	g_autoptr(AxisJsonDoc) doc = axis_meta_json_parse(LABEL, text, length, error);
	g_autoptr(GArray) ids = NULL;
	const AxisJsonNode *data;
	const AxisJsonNode *search;
	const AxisJsonNode *list;
	const AxisJsonNode *results;
	gint64 count = 0;
	guint i;
	guint j;

	*ids_out = NULL;
	*found = -1;
	if (doc == NULL || (data = data_of(doc, error)) == NULL)
		return FALSE;
	search = axis_json_member(data, "search");
	if (axis_json_type(search) != AXIS_JSON_OBJECT)
		return unreadable(error, "it has no search");
	list = axis_json_member(search, "ids");
	if (axis_json_type(list) != AXIS_JSON_ARRAY)
		return unreadable(error, "its search has no list of ids");
	/* Assumption 9: Typesense's own answer, of which only the count is read. */
	results = axis_json_member(search, "results");
	if (axis_json_type(results) == AXIS_JSON_OBJECT &&
	    axis_json_type(axis_json_member(results, "found")) == AXIS_JSON_NUMBER &&
	    axis_json_get_integer(axis_json_member(results, "found"), 0, G_GINT64_CONSTANT(1000000000), &count))
		*found = count;
	ids = g_array_new(FALSE, FALSE, sizeof(gint64));
	for (i = 0; i < axis_json_length(list) && i < MAX_ENTRIES && ids->len < AXIS_META_MAX_RESULTS; i++) {
		const AxisJsonNode *node = axis_json_element(list, i);
		gint64 value = 0;
		gboolean twice = FALSE;

		/* Assumption 9: a number, or a string of digits. */
		if (axis_json_type(node) == AXIS_JSON_STRING && !axis_meta_hardcover_id_valid(axis_json_string(node)))
			return unreadable(error, "an id of its search is not a number");
		if ((axis_json_type(node) != AXIS_JSON_NUMBER && axis_json_type(node) != AXIS_JSON_STRING) ||
		    !axis_json_get_integer(node, 1, G_GINT64_CONSTANT(999999999999), &value))
			return unreadable(error, "an id of its search is not a number");
		for (j = 0; j < ids->len && !twice; j++)
			twice = g_array_index(ids, gint64, j) == value;
		if (!twice)
			g_array_append_val(ids, value);
	}
	*ids_out = g_steal_pointer(&ids);
	return TRUE;
}

gboolean
axis_meta_hardcover_parse_books(
	const gchar  *text,
	gsize         length,
	GArray       *ids,
	GPtrArray   **titles,
	GError      **error
){
	g_autoptr(AxisJsonDoc) doc = axis_meta_json_parse(LABEL, text, length, error);
	g_autoptr(GPtrArray) out = NULL;
	const AxisJsonNode *data;
	const AxisJsonNode *list;
	guint i;
	guint j;

	*titles = NULL;
	if (doc == NULL || (data = data_of(doc, error)) == NULL)
		return FALSE;
	list = axis_json_member(data, "books");
	if (axis_json_type(list) != AXIS_JSON_ARRAY)
		return unreadable(error, "it has no list of books");
	for (i = 0; i < axis_json_length(list) && i < MAX_ENTRIES; i++) {
		if (!work_shaped(axis_json_element(list, i), FALSE))
			return unreadable(error, "a book is not of the shape Axis reads");
	}
	out = g_ptr_array_new_with_free_func((GDestroyNotify)axis_meta_title_free);
	/* In the order of the search, which is the order of relevance. */
	for (j = 0; ids != NULL && j < ids->len; j++) {
		gint64 want = g_array_index(ids, gint64, j);

		for (i = 0; i < axis_json_length(list) && i < MAX_ENTRIES; i++) {
			const AxisJsonNode *book = axis_json_element(list, i);
			AxisMetaTitle *title;

			if (id_of(axis_json_member(book, "id")) != want)
				continue;
			/* A duplicate merged into another is not a work of its own. */
			if (canonical_of(book) != 0 && canonical_of(book) != want)
				break;
			title = work_of(book, FALSE);
			if (title->title == NULL || !axis_meta_title_check(title, AXIS_META_HARDCOVER_NAME, NULL)) {
				axis_meta_title_free(title);
				break;
			}
			g_ptr_array_add(out, title);
			break;
		}
	}
	*titles = g_steal_pointer(&out);
	return TRUE;
}

/* ── An ISBN ────────────────────────────────────────────────────── */

gboolean
axis_meta_hardcover_parse_isbn(
	const gchar  *text,
	gsize         length,
	gint64       *book_id,
	GError      **error
){
	g_autoptr(AxisJsonDoc) doc = axis_meta_json_parse(LABEL, text, length, error);
	const AxisJsonNode *data;
	const AxisJsonNode *list;
	const AxisJsonNode *value;
	guint i;

	*book_id = 0;
	if (doc == NULL || (data = data_of(doc, error)) == NULL)
		return FALSE;
	list = axis_json_member(data, "editions");
	if (axis_json_type(list) != AXIS_JSON_ARRAY)
		return unreadable(error, "it has no list of editions");
	for (i = 0; i < axis_json_length(list) && i < MAX_ENTRIES; i++) {
		if (axis_json_type(axis_json_element(list, i)) != AXIS_JSON_OBJECT ||
		    !member(axis_json_element(list, i), "book_id", T_ID, TRUE, &value))
			return unreadable(error, "an edition is not of the shape Axis reads");
		if (*book_id == 0 && value != NULL)
			*book_id = id_of(value);
	}
	return TRUE;
}

/* ── A series' works (stage 4) ──────────────────────────────────── */

static const Field member_fields[] = {
	{ "position", T_NUMBER, TRUE },
	{ "details", T_STRING, TRUE },
	{ "compilation", T_BOOL, TRUE },
	{ "series", T_OBJECT, FALSE },
	{ "book", T_OBJECT, TRUE },
};

/* A brief record of @book, or %NULL when it is a duplicate merged into
 * another, has no title, or is not one Axis keeps. */
static AxisMetaTitle *
brief_of(const AxisJsonNode *book)
{
	AxisMetaTitle *title;

	if (canonical_of(book) != 0 && canonical_of(book) != id_of(axis_json_member(book, "id")))
		return NULL;
	title = work_of(book, FALSE);
	if (title->title == NULL || !axis_meta_title_check(title, AXIS_META_HARDCOVER_NAME, NULL)) {
		axis_meta_title_free(title);
		return NULL;
	}
	return title;
}

static gboolean
listed_already(
	const GPtrArray     *titles,
	const AxisMetaTitle *title
){
	guint i;

	for (i = 0; i < titles->len; i++) {
		if (g_strcmp0(((const AxisMetaTitle *)g_ptr_array_index(titles, i))->provider_id, title->provider_id) == 0)
			return TRUE;
	}
	return FALSE;
}

gboolean
axis_meta_hardcover_parse_series(
	const gchar          *text,
	gsize                 length,
	const gchar          *key,
	AxisMetaSeriesList  **out,
	GError              **error
){
	g_autoptr(AxisJsonDoc) doc = axis_meta_json_parse(LABEL, text, length, error);
	g_autoptr(AxisMetaSeriesList) result = NULL;
	g_autoptr(GHashTable) taken = NULL;
	const AxisJsonNode *data;
	const AxisJsonNode *list;
	guint i;

	*out = NULL;
	if (doc == NULL || (data = data_of(doc, error)) == NULL)
		return FALSE;
	list = axis_json_member(data, "book_series");
	if (axis_json_type(list) != AXIS_JSON_ARRAY)
		return unreadable(error, "it has no list of a series' books");
	for (i = 0; i < axis_json_length(list) && i < MAX_ENTRIES; i++) {
		const AxisJsonNode *entry = axis_json_element(list, i);
		const AxisJsonNode *book = NULL;
		g_autofree gchar *got = NULL;

		if (!shaped(entry, member_fields, G_N_ELEMENTS(member_fields)) ||
		    !shaped(axis_json_member(entry, "series"), series_fields, G_N_ELEMENTS(series_fields)))
			return unreadable(error, "a place in the series is not of the shape Axis reads");
		member(entry, "book", T_OBJECT, TRUE, &book);
		if (book != NULL && !work_shaped(book, FALSE))
			return unreadable(error, "a book of the series is not of the shape Axis reads");
		got = id_text(axis_json_member(axis_json_member(entry, "series"), "id"));
		if (g_strcmp0(got, key) != 0)
			return unreadable(error, "it is not the series that was asked for");
	}
	if (axis_json_length(list) == 0) {
		g_set_error(error, AXIS_META_ERROR, AXIS_META_ERROR_NOT_FOUND, "%s lists no book in that series", LABEL);
		return FALSE;
	}
	result = axis_meta_series_list_new();
	{
		const AxisJsonNode *series = axis_json_member(axis_json_element(list, 0), "series");
		gint64 works = -1;

		result->series->key = g_strdup(key);
		result->series->name = axis_meta_json_text(series, "name", AXIS_META_TITLE_MAX_CHARS);
		if (!axis_json_get_integer(axis_json_member(series, "primary_books_count"), 0, 100000, &works))
			works = -1;
		result->series->works = (gint)works;
	}
	if (result->series->name == NULL)
		return unreadable(error, "the series has no name");
	result->cut = axis_json_length(list) >= AXIS_META_HARDCOVER_SERIES_WORKS;
	/* Assumption 13: by place, the most read first at a place; a later work
	 * at a whole-number place already given is not a main book. */
	taken = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
	for (i = 0; i < axis_json_length(list) && i < MAX_ENTRIES; i++) {
		const AxisJsonNode *entry = axis_json_element(list, i);
		const AxisJsonNode *book = axis_json_member(entry, "book");
		gboolean compilation = FALSE;
		AxisMetaBookSeries *place;
		AxisMetaTitle *title;

		if (axis_json_type(book) != AXIS_JSON_OBJECT || (title = brief_of(book)) == NULL)
			continue;
		if (listed_already(result->titles, title)) {
			axis_meta_title_free(title);
			continue;
		}
		axis_json_get_boolean(axis_json_member(entry, "compilation"), &compilation);
		place = g_new0(AxisMetaBookSeries, 1);
		place->key = g_strdup(key);
		place->name = g_strdup(result->series->name);
		place->works = result->series->works;
		place->position = position_of(entry);
		place->main = place->position != NULL && axis_meta_book_position_whole(place->position) && !compilation &&
			!title->book->compilation && !title->book->partial &&
			!g_hash_table_contains(taken, place->position);
		if (place->main)
			g_hash_table_add(taken, g_strdup(place->position));
		g_ptr_array_add(result->titles, title);
		g_ptr_array_add(result->places, place);
	}
	/* Entries none of which is a book Axis keeps (each with no book, or a
	 * book merged into another or with no title) are no list of the series:
	 * read as one, they would take every member out of it. */
	if (result->titles->len == 0) {
		g_set_error(error, AXIS_META_ERROR, AXIS_META_ERROR_NOT_FOUND, "%s lists no book in that series", LABEL);
		return FALSE;
	}
	*out = g_steal_pointer(&result);
	return TRUE;
}

/* ── An author's works (stage 5) ────────────────────────────────── */

static const Field credit_fields[] = {
	{ "contribution", T_STRING, TRUE },
	{ "book", T_OBJECT, TRUE },
};

static const Field language_edition_fields[] = {
	{ "id", T_ID, FALSE },
	{ "language", T_OBJECT, TRUE },
};

/* The editions of an author's work as asked for (their ids and languages):
 * evidence of the work's language. */
static void
add_languages(
	AxisMetaTitle      *title,
	const AxisJsonNode *list
){
	AxisMetaBook *book = title->book;
	guint i;

	book->editions = g_ptr_array_new_with_free_func((GDestroyNotify)axis_meta_book_edition_free);
	for (i = 0; i < axis_json_length(list) && i < MAX_ENTRIES && book->editions->len < AXIS_META_BOOK_MAX_EDITIONS;
	     i++) {
		const AxisJsonNode *entry = axis_json_element(list, i);
		AxisMetaBookEdition *edition = g_new0(AxisMetaBookEdition, 1);
		gboolean twice = FALSE;
		guint j;

		edition->key = id_text(axis_json_member(entry, "id"));
		edition->language = language_of(axis_json_member(entry, "language"));
		for (j = 0; j < book->editions->len && !twice; j++)
			twice = strcmp(((const AxisMetaBookEdition *)g_ptr_array_index(book->editions, j))->key, edition->key) == 0;
		if (twice) {
			axis_meta_book_edition_free(edition);
			continue;
		}
		g_ptr_array_add(book->editions, edition);
	}
}

gboolean
axis_meta_hardcover_parse_author_works(
	const gchar  *text,
	gsize         length,
	GPtrArray   **titles,
	guint        *entries,
	GError      **error
){
	g_autoptr(AxisJsonDoc) doc = axis_meta_json_parse(LABEL, text, length, error);
	g_autoptr(GPtrArray) out = NULL;
	const AxisJsonNode *data;
	const AxisJsonNode *list;
	guint i;

	*titles = NULL;
	*entries = 0;
	if (doc == NULL || (data = data_of(doc, error)) == NULL)
		return FALSE;
	list = axis_json_member(data, "contributions");
	if (axis_json_type(list) != AXIS_JSON_ARRAY)
		return unreadable(error, "it has no list of an author's books");
	for (i = 0; i < axis_json_length(list) && i < MAX_ENTRIES; i++) {
		const AxisJsonNode *entry = axis_json_element(list, i);
		const AxisJsonNode *book = NULL;
		const AxisJsonNode *editions = NULL;

		if (!shaped(entry, credit_fields, G_N_ELEMENTS(credit_fields)))
			return unreadable(error, "a book of the author is not of the shape Axis reads");
		member(entry, "book", T_OBJECT, TRUE, &book);
		if (book == NULL)
			continue;
		if (!work_shaped(book, FALSE) || !member(book, "editions", T_LIST, FALSE, &editions) ||
		    !all_shaped(editions, language_edition_fields, G_N_ELEMENTS(language_edition_fields), "language",
		        language_fields, G_N_ELEMENTS(language_fields)))
			return unreadable(error, "a book of the author is not of the shape Axis reads");
	}
	out = g_ptr_array_new_with_free_func((GDestroyNotify)axis_meta_title_free);
	for (i = 0; i < axis_json_length(list) && i < MAX_ENTRIES; i++) {
		const AxisJsonNode *entry = axis_json_element(list, i);
		const AxisJsonNode *book = axis_json_member(entry, "book");
		AxisMetaTitle *title;

		/* Assumption 14: a work the author wrote, not one translated, edited
		 * or introduced. */
		if (axis_json_type(book) != AXIS_JSON_OBJECT ||
		    strcmp(role_of(axis_json_string(axis_json_member(entry, "contribution"))), "author") != 0 ||
		    (title = brief_of(book)) == NULL)
			continue;
		if (listed_already(out, title)) {
			axis_meta_title_free(title);
			continue;
		}
		add_languages(title, axis_json_member(book, "editions"));
		g_ptr_array_add(out, title);
	}
	*entries = MIN(axis_json_length(list), MAX_ENTRIES);
	*titles = g_steal_pointer(&out);
	return TRUE;
}
