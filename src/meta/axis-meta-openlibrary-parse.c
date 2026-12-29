/*
 * axis-meta-openlibrary-parse.c - Open Library's answers, read into the
 * metadata model
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */

#include "meta/axis-meta-openlibrary-parse.h"

#include <string.h>

#include "meta/axis-meta-json.h"

#define LABEL "Open Library"

/* How many members of a list are looked at, whatever the answer holds. */
#define MAX_ENTRIES 500

/* The longest date text read. */
#define MAX_DATE_BYTES 64

static gboolean
unreadable(
	GError      **error,
	const gchar  *why
){
	return axis_meta_json_unreadable(LABEL, error, why);
}

/* ── Keys and references ────────────────────────────────────────── */

gboolean
axis_meta_openlibrary_key_valid(
	const gchar *key,
	gchar        kind
){
	gsize n;
	gsize i;

	if (key == NULL || key[0] != 'O' || key[1] != 'L')
		return FALSE;
	n = strlen(key);
	if (n < 4 || n > 15 || key[n - 1] != kind || key[2] == '0')
		return FALSE;
	for (i = 2; i < n - 1; i++) {
		if (!g_ascii_isdigit(key[i]))
			return FALSE;
	}
	return TRUE;
}

gchar *
axis_meta_openlibrary_key_of(
	const gchar *path,
	const gchar *prefix,
	gchar        kind
){
	if (path == NULL || !g_str_has_prefix(path, prefix))
		return NULL;
	if (!axis_meta_openlibrary_key_valid(path + strlen(prefix), kind))
		return NULL;
	return g_strdup(path + strlen(prefix));
}

gboolean
axis_meta_openlibrary_cover_ref_valid(const gchar *ref)
{
	gsize n;
	gsize i;

	if (ref == NULL || !g_str_has_prefix(ref, "/b/id/"))
		return FALSE;
	n = strlen(ref);
	if (n < 7 || n > 18 || ref[6] == '0')
		return FALSE;
	for (i = 6; i < n; i++) {
		if (!g_ascii_isdigit(ref[i]))
			return FALSE;
	}
	return TRUE;
}

/* "/b/id/<id>" of a cover id that is a whole positive number. */
static gchar *
cover_ref(const AxisJsonNode *node)
{
	gint64 id = 0;

	if (axis_json_type(node) != AXIS_JSON_NUMBER || !axis_json_get_integer(node, 1, 999999999999, &id))
		return NULL;
	return g_strdup_printf("/b/id/%" G_GINT64_FORMAT, id);
}

/* The first positive cover of a list of cover ids (some are -1). */
static gchar *
first_cover(const AxisJsonNode *list)
{
	guint i;

	if (axis_json_type(list) != AXIS_JSON_ARRAY)
		return NULL;
	for (i = 0; i < axis_json_length(list) && i < MAX_ENTRIES; i++) {
		gchar *ref = cover_ref(axis_json_element(list, i));

		if (ref != NULL)
			return ref;
	}
	return NULL;
}

/* ── Dates ──────────────────────────────────────────────────────── */

static const gchar *const months[] = {
	"january", "february", "march", "april", "may", "june", "july", "august", "september", "october", "november",
	"december"
};

/* 1 to 12 for a month's name or its first three letters ("sept" too), 0
 * for anything else. */
static gint
month_of(const gchar *word)
{
	gsize n = strlen(word);
	guint i;

	if (n < 3)
		return 0;
	for (i = 0; i < G_N_ELEMENTS(months); i++) {
		if (g_ascii_strcasecmp(word, months[i]) == 0 || (n == 3 && g_ascii_strncasecmp(word, months[i], 3) == 0))
			return (gint)i + 1;
	}
	if (g_ascii_strcasecmp(word, "sept") == 0)
		return 9;
	return 0;
}

static gboolean
all_digits(
	const gchar *text,
	gsize        min,
	gsize        max
){
	gsize n = strlen(text);
	gsize i;

	if (n < min || n > max)
		return FALSE;
	for (i = 0; i < n; i++) {
		if (!g_ascii_isdigit(text[i]))
			return FALSE;
	}
	return TRUE;
}

/* The words of @text: runs of letters or of digits (an ordinal's "3rd" is
 * two words), at most @max of them. */
static GPtrArray *
words_of(
	const gchar *text,
	guint        max
){
	GPtrArray *words = g_ptr_array_new_with_free_func(g_free);
	const gchar *p = text;

	while (*p != '\0' && words->len <= max) {
		const gchar *start = p;

		if (g_ascii_isdigit(*p)) {
			while (g_ascii_isdigit(*p))
				p++;
		} else if (g_ascii_isalpha(*p)) {
			while (g_ascii_isalpha(*p))
				p++;
		} else {
			p++;
			continue;
		}
		g_ptr_array_add(words, g_strndup(start, (gsize)(p - start)));
	}
	return words;
}

static gboolean
set_date(
	gint                    year,
	gint                    month,
	gint                    day,
	AxisMetaDatePrecision   precision,
	gchar                 **date,
	AxisMetaDatePrecision  *out
){
	gchar text[16];

	if (!axis_meta_year_valid(year) || month < 1 || month > 12 || day < 1 || day > 31)
		return FALSE;
	g_snprintf(text, sizeof(text), "%04d-%02d-%02d", year, month, day);
	if (!axis_meta_date_valid(text))
		return FALSE;
	*date = g_strdup(text);
	*out = precision;
	return TRUE;
}

static gint
number(const gchar *word)
{
	return (gint)g_ascii_strtoll(word, NULL, 10);
}

/* An ordinal's ending after a day ("3rd", "21st"). */
static gboolean
ordinal(const gchar *word)
{
	return g_ascii_strcasecmp(word, "st") == 0 || g_ascii_strcasecmp(word, "nd") == 0 ||
		g_ascii_strcasecmp(word, "rd") == 0 || g_ascii_strcasecmp(word, "th") == 0;
}

gboolean
axis_meta_openlibrary_date(
	const gchar            *text,
	gchar                 **date,
	AxisMetaDatePrecision  *precision
){
	g_autoptr(GPtrArray) all = NULL;
	g_autoptr(GPtrArray) words = NULL;
	const gchar *only_year = NULL;
	guint years = 0;
	guint i;

	*date = NULL;
	*precision = AXIS_META_DATE_UNKNOWN;
	if (text == NULL || strlen(text) > MAX_DATE_BYTES)
		return FALSE;
	/* "2005-03-03", "2005-03". */
	if (strlen(text) == 10 && axis_meta_date_valid(text))
		return set_date(number(text), number(text + 5), number(text + 8), AXIS_META_DATE_DAY, date, precision);
	if (strlen(text) == 7 && text[4] == '-' && g_ascii_isdigit(text[5]) && g_ascii_isdigit(text[6])) {
		g_autofree gchar *year = g_strndup(text, 4);

		if (all_digits(year, 4, 4))
			return set_date(number(year), number(text + 5), 1, AXIS_META_DATE_MONTH, date, precision);
	}
	all = words_of(text, 8);
	if (all->len > 8)
		return FALSE;
	/* Ordinal endings are not words of their own. */
	words = g_ptr_array_new();
	for (i = 0; i < all->len; i++) {
		const gchar *word = g_ptr_array_index(all, i);

		if (ordinal(word) && i > 0 && all_digits(g_ptr_array_index(all, i - 1), 1, 2))
			continue;
		g_ptr_array_add(words, (gpointer)word);
		if (all_digits(word, 4, 4)) {
			years++;
			only_year = word;
		}
	}
#define W(n) ((const gchar *)g_ptr_array_index(words, (n)))
	if (words->len == 1 && all_digits(W(0), 4, 4))
		return set_date(number(W(0)), 1, 1, AXIS_META_DATE_YEAR, date, precision);
	if (words->len == 2 && month_of(W(0)) > 0 && all_digits(W(1), 4, 4))
		return set_date(number(W(1)), month_of(W(0)), 1, AXIS_META_DATE_MONTH, date, precision);
	if (words->len == 3 && month_of(W(0)) > 0 && all_digits(W(1), 1, 2) && all_digits(W(2), 4, 4))
		return set_date(number(W(2)), month_of(W(0)), number(W(1)), AXIS_META_DATE_DAY, date, precision);
	if (words->len == 3 && all_digits(W(0), 1, 2) && month_of(W(1)) > 0 && all_digits(W(2), 4, 4))
		return set_date(number(W(2)), month_of(W(1)), number(W(0)), AXIS_META_DATE_DAY, date, precision);
#undef W
	/* "c1988", "[1988?]", "1988 printing": one year and nothing else that
	 * reads as a date. */
	if (years == 1)
		return set_date(number(only_year), 1, 1, AXIS_META_DATE_YEAR, date, precision);
	return FALSE;
}

const gchar *
axis_meta_openlibrary_format_of(const gchar *physical_format)
{
	g_autofree gchar *lower = NULL;

	if (physical_format == NULL || physical_format[0] == '\0')
		return NULL;
	lower = g_ascii_strdown(physical_format, MIN(strlen(physical_format), 100));
	if (strstr(lower, "ebook") != NULL || strstr(lower, "e-book") != NULL || strstr(lower, "electronic") != NULL ||
	    strstr(lower, "kindle") != NULL || strstr(lower, "epub") != NULL || strstr(lower, "digital") != NULL)
		return "ebook";
	if (strstr(lower, "audio") != NULL || strstr(lower, "mp3") != NULL || strstr(lower, "cassette") != NULL ||
	    strcmp(lower, "cd") == 0)
		return "audio";
	return "print";
}

/* ── Shared pieces ──────────────────────────────────────────────── */

/* The text of a string member, or of the "value" of an object member (a
 * description is either). */
static gchar *
text_or_value(
	const AxisJsonNode *object,
	const gchar        *name,
	guint               max_chars
){
	const AxisJsonNode *node = axis_json_member(object, name);

	if (axis_json_type(node) == AXIS_JSON_OBJECT)
		node = axis_json_member(node, "value");
	return axis_meta_clean_text(axis_json_string(node), max_chars);
}

/* The first string of a list member, cleaned. */
static gchar *
first_text(
	const AxisJsonNode *object,
	const gchar        *name,
	guint               max_chars
){
	const AxisJsonNode *list = axis_json_member(object, name);
	guint i;

	if (axis_json_type(list) != AXIS_JSON_ARRAY)
		return NULL;
	for (i = 0; i < axis_json_length(list) && i < MAX_ENTRIES; i++) {
		gchar *text = axis_meta_clean_text(axis_json_string(axis_json_element(list, i)), max_chars);

		if (text != NULL)
			return text;
	}
	return NULL;
}

/* A work's people from a search's parallel lists of names and keys. */
static void
add_people(
	AxisMetaTitle      *title,
	const AxisJsonNode *doc
){
	const AxisJsonNode *names = axis_json_member(doc, "author_name");
	const AxisJsonNode *keys = axis_json_member(doc, "author_key");
	guint n;
	guint i;

	if (axis_json_type(names) != AXIS_JSON_ARRAY)
		return;
	n = MIN(axis_json_length(names), AXIS_META_BOOK_MAX_CREDITS);
	if (title->book == NULL)
		title->book = axis_meta_book_new();
	for (i = 0; i < n; i++) {
		const gchar *name = axis_json_string(axis_json_element(names, i));
		const gchar *key = axis_json_type(keys) == AXIS_JSON_ARRAY && axis_json_length(keys) == axis_json_length(names) ?
			axis_json_string(axis_json_element(keys, i)) : NULL;

		/* Open Library's people are authors; their roles are not given. */
		axis_meta_book_add_credit(title->book, axis_meta_openlibrary_key_valid(key, 'A') ? key : NULL, name,
			"author");
	}
}

static AxisMetaTitle *
work_new(const gchar *key)
{
	AxisMetaTitle *title = axis_meta_title_new(AXIS_META_KIND_BOOK);

	title->provider = g_strdup(AXIS_META_OPENLIBRARY_NAME);
	title->provider_id = g_strdup(key);
	axis_meta_title_add_id(title, AXIS_META_OPENLIBRARY_NAME, key);
	title->book = axis_meta_book_new();
	/* Open Library has no adult mark: every answer says "not marked". */
	title->adult_known = TRUE;
	return title;
}

/* The first publication of a year only. */
static void
set_year(
	AxisMetaTitle *title,
	gint           year
){
	if (!axis_meta_year_valid(year) || title->release_date != NULL)
		return;
	title->year = year;
	title->release_date = g_strdup_printf("%04d-01-01", year);
	title->book->precision = AXIS_META_DATE_YEAR;
}

/* ── Search ─────────────────────────────────────────────────────── */

static const AxisJsonNode *
docs_of(
	AxisJsonDoc  *doc,
	GError      **error
){
	const AxisJsonNode *docs = axis_json_member(axis_json_doc_get_root(doc), "docs");

	if (axis_json_type(docs) != AXIS_JSON_ARRAY) {
		unreadable(error, "it has no list of results");
		return NULL;
	}
	return docs;
}

gboolean
axis_meta_openlibrary_parse_search(
	const gchar  *data,
	gsize         length,
	GPtrArray   **titles,
	gint64       *found,
	GError      **error
){
	g_autoptr(AxisJsonDoc) doc = axis_meta_json_parse(LABEL, data, length, error);
	g_autoptr(GPtrArray) out = NULL;
	const AxisJsonNode *docs;
	const AxisJsonNode *count;
	gint64 number = 0;
	guint i;
	guint j;

	*titles = NULL;
	*found = -1;
	if (doc == NULL || (docs = docs_of(doc, error)) == NULL)
		return FALSE;
	count = axis_json_member(axis_json_doc_get_root(doc), "numFound");
	if (axis_json_type(count) == AXIS_JSON_NUMBER && axis_json_get_integer(count, 0, G_GINT64_CONSTANT(1000000000),
	        &number))
		*found = number;
	out = g_ptr_array_new_with_free_func((GDestroyNotify)axis_meta_title_free);
	for (i = 0; i < axis_json_length(docs) && i < MAX_ENTRIES && out->len < AXIS_META_OPENLIBRARY_RESULTS; i++) {
		const AxisJsonNode *entry = axis_json_element(docs, i);
		g_autofree gchar *key = axis_meta_openlibrary_key_of(axis_json_string(axis_json_member(entry, "key")),
			"/works/", 'W');
		g_autofree gchar *name = axis_meta_json_text(entry, "title", AXIS_META_TITLE_MAX_CHARS);
		gboolean twice = FALSE;
		AxisMetaTitle *title;

		if (key == NULL || name == NULL)
			continue;
		for (j = 0; j < out->len && !twice; j++)
			twice = strcmp(((AxisMetaTitle *)g_ptr_array_index(out, j))->provider_id, key) == 0;
		if (twice)
			continue;
		title = work_new(key);
		title->title = g_steal_pointer(&name);
		title->book->subtitle = axis_meta_json_text(entry, "subtitle", AXIS_META_TITLE_MAX_CHARS);
		set_year(title, axis_meta_json_int(entry, "first_publish_year", AXIS_META_YEAR_MIN, AXIS_META_YEAR_MAX));
		title->poster_ref = cover_ref(axis_json_member(entry, "cover_i"));
		add_people(title, entry);
		if (!axis_meta_title_check(title, AXIS_META_OPENLIBRARY_NAME, NULL)) {
			axis_meta_title_free(title);
			continue;
		}
		g_ptr_array_add(out, title);
	}
	*titles = g_steal_pointer(&out);
	return TRUE;
}

/* ── A work ─────────────────────────────────────────────────────── */

gboolean
axis_meta_openlibrary_parse_work(
	const gchar     *data,
	gsize            length,
	const gchar     *id,
	AxisMetaTitle  **title_out,
	GError         **error
){
	g_autoptr(AxisJsonDoc) doc = axis_meta_json_parse(LABEL, data, length, error);
	g_autoptr(AxisMetaTitle) title = NULL;
	g_autofree gchar *key = NULL;
	g_autofree gchar *first = NULL;
	g_autofree gchar *problem = NULL;
	const AxisJsonNode *root;
	const AxisJsonNode *type;

	*title_out = NULL;
	if (doc == NULL)
		return FALSE;
	root = axis_json_doc_get_root(doc);
	key = axis_meta_openlibrary_key_of(axis_json_string(axis_json_member(root, "key")), "/works/", 'W');
	if (key == NULL || g_strcmp0(key, id) != 0)
		return unreadable(error, "it is not the work that was asked for");
	/* A work merged into another is a redirect record: not a work. */
	type = axis_json_member(axis_json_member(root, "type"), "key");
	if (axis_json_type(type) == AXIS_JSON_STRING && g_strcmp0(axis_json_string(type), "/type/work") != 0)
		return unreadable(error, "it is not a work");
	title = work_new(key);
	title->detail = TRUE;
	title->title = axis_meta_json_text(root, "title", AXIS_META_TITLE_MAX_CHARS);
	if (title->title == NULL)
		return unreadable(error, "the work has no title");
	title->book->subtitle = axis_meta_json_text(root, "subtitle", AXIS_META_TITLE_MAX_CHARS);
	title->overview = text_or_value(root, "description", AXIS_META_OVERVIEW_MAX_CHARS);
	title->poster_ref = first_cover(axis_json_member(root, "covers"));
	first = axis_meta_clean_text(axis_json_string(axis_json_member(root, "first_publish_date")), MAX_DATE_BYTES);
	if (first != NULL) {
		g_autofree gchar *date = NULL;
		AxisMetaDatePrecision precision = AXIS_META_DATE_UNKNOWN;

		if (axis_meta_openlibrary_date(first, &date, &precision)) {
			title->release_date = g_steal_pointer(&date);
			title->year = axis_meta_json_year_of(title->release_date);
			title->book->precision = precision;
		}
	}
	if (!axis_meta_title_check(title, AXIS_META_OPENLIBRARY_NAME, &problem))
		return unreadable(error, problem);
	*title_out = g_steal_pointer(&title);
	return TRUE;
}

gboolean
axis_meta_openlibrary_parse_people(
	const gchar    *data,
	gsize           length,
	const gchar    *id,
	AxisMetaTitle  *title,
	GError        **error
){
	g_autoptr(AxisJsonDoc) doc = axis_meta_json_parse(LABEL, data, length, error);
	const AxisJsonNode *docs;
	const AxisJsonNode *entry;
	g_autofree gchar *key = NULL;
	g_autofree gchar *problem = NULL;

	if (doc == NULL || (docs = docs_of(doc, error)) == NULL)
		return FALSE;
	if (axis_json_length(docs) == 0)
		return TRUE;
	entry = axis_json_element(docs, 0);
	key = axis_meta_openlibrary_key_of(axis_json_string(axis_json_member(entry, "key")), "/works/", 'W');
	if (key == NULL || g_strcmp0(key, id) != 0)
		return unreadable(error, "its result is not the work that was asked for");
	if (title->book == NULL)
		title->book = axis_meta_book_new();
	g_clear_pointer(&title->book->credits, g_ptr_array_unref);
	add_people(title, entry);
	if (title->book->credits == NULL)
		title->book->credits = g_ptr_array_new_with_free_func((GDestroyNotify)axis_meta_book_credit_free);
	set_year(title, axis_meta_json_int(entry, "first_publish_year", AXIS_META_YEAR_MIN, AXIS_META_YEAR_MAX));
	if (!axis_meta_title_check(title, AXIS_META_OPENLIBRARY_NAME, &problem))
		return unreadable(error, problem);
	return TRUE;
}

/* ── Editions ───────────────────────────────────────────────────── */

/* The code of a language reference ("/languages/eng"). */
static gchar *
language_of(const AxisJsonNode *list)
{
	const gchar *path;

	if (axis_json_type(list) != AXIS_JSON_ARRAY || axis_json_length(list) == 0)
		return NULL;
	path = axis_json_string(axis_json_member(axis_json_element(list, 0), "key"));
	if (path == NULL || !g_str_has_prefix(path, "/languages/") || !axis_meta_language_valid(path + 11))
		return NULL;
	return g_strdup(path + 11);
}

/* The first valid ISBN of a list, as an ISBN-13. */
static gchar *
first_isbn(const AxisJsonNode *list)
{
	guint i;

	if (axis_json_type(list) != AXIS_JSON_ARRAY)
		return NULL;
	for (i = 0; i < axis_json_length(list) && i < MAX_ENTRIES; i++) {
		gchar *isbn = axis_meta_isbn13_of(axis_json_string(axis_json_element(list, i)));

		if (isbn != NULL)
			return isbn;
	}
	return NULL;
}

/* One edition record, or %NULL when it has neither a key nor an ISBN. */
static AxisMetaBookEdition *
edition_of(const AxisJsonNode *entry)
{
	AxisMetaBookEdition *edition;
	g_autofree gchar *published = NULL;

	if (axis_json_type(entry) != AXIS_JSON_OBJECT)
		return NULL;
	edition = g_new0(AxisMetaBookEdition, 1);
	edition->key = axis_meta_openlibrary_key_of(axis_json_string(axis_json_member(entry, "key")), "/books/", 'M');
	edition->isbn13 = first_isbn(axis_json_member(entry, "isbn_13"));
	if (edition->isbn13 == NULL)
		edition->isbn13 = first_isbn(axis_json_member(entry, "isbn_10"));
	if (edition->key == NULL && edition->isbn13 == NULL) {
		axis_meta_book_edition_free(edition);
		return NULL;
	}
	edition->isbn10 = edition->isbn13 != NULL ? axis_meta_isbn10_of(edition->isbn13) : NULL;
	edition->title = axis_meta_json_text(entry, "title", AXIS_META_TITLE_MAX_CHARS);
	edition->language = language_of(axis_json_member(entry, "languages"));
	edition->format = g_strdup(axis_meta_openlibrary_format_of(axis_json_string(axis_json_member(entry,
		"physical_format"))));
	edition->publisher = first_text(entry, "publishers", AXIS_META_NAME_MAX_CHARS);
	published = axis_meta_clean_text(axis_json_string(axis_json_member(entry, "publish_date")), MAX_DATE_BYTES);
	if (published != NULL)
		axis_meta_openlibrary_date(published, &edition->date, &edition->precision);
	return edition;
}

gboolean
axis_meta_openlibrary_parse_editions(
	const gchar  *data,
	gsize         length,
	GPtrArray   **editions,
	GError      **error
){
	g_autoptr(AxisJsonDoc) doc = axis_meta_json_parse(LABEL, data, length, error);
	g_autoptr(GPtrArray) out = NULL;
	const AxisJsonNode *entries;
	guint i;
	guint j;

	*editions = NULL;
	if (doc == NULL)
		return FALSE;
	entries = axis_json_member(axis_json_doc_get_root(doc), "entries");
	if (axis_json_type(entries) != AXIS_JSON_ARRAY)
		return unreadable(error, "it has no list of editions");
	out = g_ptr_array_new_with_free_func((GDestroyNotify)axis_meta_book_edition_free);
	for (i = 0; i < axis_json_length(entries) && i < MAX_ENTRIES && out->len < AXIS_META_OPENLIBRARY_EDITIONS; i++) {
		AxisMetaBookEdition *edition = edition_of(axis_json_element(entries, i));
		gboolean twice = FALSE;

		if (edition == NULL)
			continue;
		for (j = 0; j < out->len && !twice; j++) {
			const AxisMetaBookEdition *other = g_ptr_array_index(out, j);

			twice = (edition->isbn13 != NULL && g_strcmp0(other->isbn13, edition->isbn13) == 0) ||
				(edition->key != NULL && g_strcmp0(other->key, edition->key) == 0);
		}
		if (twice) {
			axis_meta_book_edition_free(edition);
			continue;
		}
		g_ptr_array_add(out, edition);
	}
	*editions = g_steal_pointer(&out);
	return TRUE;
}

gboolean
axis_meta_openlibrary_parse_edition(
	const gchar           *data,
	gsize                  length,
	AxisMetaBookEdition  **edition_out,
	gchar                **work,
	GError               **error
){
	g_autoptr(AxisJsonDoc) doc = axis_meta_json_parse(LABEL, data, length, error);
	const AxisJsonNode *root;
	const AxisJsonNode *works;
	AxisMetaBookEdition *edition;

	*edition_out = NULL;
	*work = NULL;
	if (doc == NULL)
		return FALSE;
	root = axis_json_doc_get_root(doc);
	works = axis_json_member(root, "works");
	if (axis_json_type(works) == AXIS_JSON_ARRAY && axis_json_length(works) > 0)
		*work = axis_meta_openlibrary_key_of(axis_json_string(axis_json_member(axis_json_element(works, 0), "key")),
			"/works/", 'W');
	edition = edition_of(root);
	if (edition == NULL || edition->key == NULL || *work == NULL) {
		axis_meta_book_edition_free(edition);
		g_clear_pointer(work, g_free);
		return unreadable(error, "it is not an edition of a work");
	}
	edition->cover_ref = first_cover(axis_json_member(root, "covers"));
	*edition_out = edition;
	return TRUE;
}
