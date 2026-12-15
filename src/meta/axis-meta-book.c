/*
 * axis-meta-book.c - the books part of a provider's answer, and ISBNs
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */

#include "meta/axis-meta-book.h"

#include <string.h>

#include "meta/axis-meta-model.h"

static const gchar *const precision_names[] = { NULL, "day", "month", "year" };

const gchar *
axis_meta_date_precision_to_string(AxisMetaDatePrecision precision)
{
	if ((guint)precision >= G_N_ELEMENTS(precision_names))
		return NULL;
	return precision_names[precision];
}

AxisMetaDatePrecision
axis_meta_date_precision_from_string(const gchar *text)
{
	guint i;

	for (i = 1; text != NULL && i < G_N_ELEMENTS(precision_names); i++) {
		if (strcmp(text, precision_names[i]) == 0)
			return (AxisMetaDatePrecision)i;
	}
	return AXIS_META_DATE_UNKNOWN;
}

/* ── Records ────────────────────────────────────────────────────── */

void
axis_meta_book_credit_free(AxisMetaBookCredit *credit)
{
	if (credit == NULL)
		return;
	g_free(credit->key);
	g_free(credit->name);
	g_free(credit->role);
	g_free(credit);
}

void
axis_meta_book_edition_free(AxisMetaBookEdition *edition)
{
	if (edition == NULL)
		return;
	g_free(edition->key);
	g_free(edition->isbn13);
	g_free(edition->isbn10);
	g_free(edition->asin);
	g_free(edition->title);
	g_free(edition->language);
	g_free(edition->format);
	g_free(edition->publisher);
	g_free(edition->date);
	g_free(edition);
}

void
axis_meta_book_series_free(AxisMetaBookSeries *series)
{
	if (series == NULL)
		return;
	g_free(series->key);
	g_free(series->name);
	g_free(series->position);
	g_free(series);
}

AxisMetaBook *
axis_meta_book_new(void)
{
	return g_new0(AxisMetaBook, 1);
}

void
axis_meta_book_free(AxisMetaBook *book)
{
	if (book == NULL)
		return;
	if (book->credits != NULL)
		g_ptr_array_unref(book->credits);
	if (book->editions != NULL)
		g_ptr_array_unref(book->editions);
	if (book->series != NULL)
		g_ptr_array_unref(book->series);
	g_free(book->subtitle);
	g_free(book);
}

/* ── Places in a series ─────────────────────────────────────────── */

gchar *
axis_meta_book_position_of(gdouble number)
{
	gint64 thousandths;
	gint64 whole;
	gint64 fraction;
	gchar *text;
	gsize n;

	if (!(number >= 0 && number <= AXIS_META_BOOK_MAX_POSITION))
		return NULL;
	thousandths = (gint64)(number * 1000.0 + 0.5);
	whole = thousandths / 1000;
	fraction = thousandths % 1000;
	if (whole > AXIS_META_BOOK_MAX_POSITION)
		return NULL;
	if (fraction == 0)
		return g_strdup_printf("%" G_GINT64_FORMAT, whole);
	text = g_strdup_printf("%" G_GINT64_FORMAT ".%03" G_GINT64_FORMAT, whole, fraction);
	n = strlen(text);
	while (text[n - 1] == '0')
		text[--n] = '\0';
	return text;
}

/* One number of a place: 1 to 5 digits, then optionally '.' and 1 to 3;
 * *@end after it, *@value its value. */
static gboolean
position_number(
	const gchar  *text,
	const gchar **end,
	gdouble      *value
){
	const gchar *p = text;
	guint n = 0;
	guint f = 0;

	while (g_ascii_isdigit(*p) && n < 6) {
		p++;
		n++;
	}
	if (n == 0 || n > 5)
		return FALSE;
	if (*p == '.') {
		p++;
		while (g_ascii_isdigit(*p) && f < 4) {
			p++;
			f++;
		}
		if (f == 0 || f > 3)
			return FALSE;
	}
	*value = g_ascii_strtod(text, NULL);
	*end = p;
	return TRUE;
}

gboolean
axis_meta_book_position_valid(const gchar *position)
{
	const gchar *end = NULL;
	gdouble first = 0;
	gdouble last = 0;

	if (position == NULL || !position_number(position, &end, &first))
		return FALSE;
	if (*end == '\0')
		return TRUE;
	if (*end != '-' || !position_number(end + 1, &end, &last) || *end != '\0')
		return FALSE;
	return last >= first;
}

gboolean
axis_meta_book_position_whole(const gchar *position)
{
	const gchar *p;

	if (!axis_meta_book_position_valid(position))
		return FALSE;
	for (p = position; *p != '\0'; p++) {
		if (!g_ascii_isdigit(*p))
			return FALSE;
	}
	return TRUE;
}

static const gchar *const roles[] = { "author", "editor", "translator", "illustrator", "contributor", NULL };

gboolean
axis_meta_book_role_valid(const gchar *role)
{
	return role != NULL && g_strv_contains(roles, role);
}

gboolean
axis_meta_book_format_valid(const gchar *format)
{
	return g_strcmp0(format, "ebook") == 0 || g_strcmp0(format, "print") == 0 || g_strcmp0(format, "audio") == 0;
}

gboolean
axis_meta_book_add_credit(
	AxisMetaBook *book,
	const gchar  *key,
	const gchar  *name,
	const gchar  *role
){
	g_autofree gchar *clean = axis_meta_clean_text(name, AXIS_META_NAME_MAX_CHARS);
	AxisMetaBookCredit *credit;

	if (clean == NULL || !axis_meta_book_role_valid(role))
		return FALSE;
	if (book->credits == NULL)
		book->credits = g_ptr_array_new_with_free_func((GDestroyNotify)axis_meta_book_credit_free);
	if (book->credits->len >= AXIS_META_BOOK_MAX_CREDITS)
		return FALSE;
	credit = g_new0(AxisMetaBookCredit, 1);
	credit->key = g_strdup(key);
	credit->name = g_steal_pointer(&clean);
	credit->role = g_strdup(role);
	g_ptr_array_add(book->credits, credit);
	return TRUE;
}

/* ── Checking ───────────────────────────────────────────────────── */

static gboolean
refuse(
	gchar      **problem,
	const gchar *text
){
	if (problem != NULL)
		*problem = g_strdup(text);
	return FALSE;
}

static gboolean
clean_or_null(
	const gchar *text,
	guint        max_chars
){
	g_autofree gchar *again = NULL;

	if (text == NULL)
		return TRUE;
	if (!g_utf8_validate(text, -1, NULL))
		return FALSE;
	again = axis_meta_clean_text(text, max_chars);
	return again != NULL && strcmp(again, text) == 0;
}

/* Ten letters and digits, upper case. */
static gboolean
asin_valid(const gchar *asin)
{
	guint i;

	if (asin == NULL || strlen(asin) != 10)
		return FALSE;
	for (i = 0; i < 10; i++) {
		if (!g_ascii_isdigit(asin[i]) && !g_ascii_isupper(asin[i]))
			return FALSE;
	}
	return TRUE;
}

/* A date at its precision's first day. */
static gboolean
date_at_precision(
	const gchar           *date,
	AxisMetaDatePrecision  precision
){
	if (date == NULL)
		return precision == AXIS_META_DATE_UNKNOWN || precision == AXIS_META_DATE_YEAR;
	if (!axis_meta_date_valid(date))
		return FALSE;
	switch (precision) {
	case AXIS_META_DATE_DAY:
		return TRUE;
	case AXIS_META_DATE_MONTH:
		return strcmp(date + 8, "01") == 0;
	case AXIS_META_DATE_YEAR:
		return strcmp(date + 5, "01-01") == 0;
	default:
		return FALSE;
	}
}

gboolean
axis_meta_book_check(
	const AxisMetaBook  *book,
	const gchar         *provider,
	gchar              **problem
){
	guint i;
	guint j;

	if (book == NULL)
		return refuse(problem, "it has no books part");
	if ((guint)book->precision > AXIS_META_DATE_YEAR)
		return refuse(problem, "the precision of its date is not one Axis knows");
	if (!clean_or_null(book->subtitle, AXIS_META_TITLE_MAX_CHARS))
		return refuse(problem, "its subtitle is not clean");
	if (book->credits != NULL) {
		if (book->credits->len > AXIS_META_BOOK_MAX_CREDITS)
			return refuse(problem, "it names too many people");
		for (i = 0; i < book->credits->len; i++) {
			const AxisMetaBookCredit *credit = g_ptr_array_index(book->credits, i);

			if (credit->name == NULL || !clean_or_null(credit->name, AXIS_META_NAME_MAX_CHARS))
				return refuse(problem, "a person's name is not clean");
			if (!axis_meta_book_role_valid(credit->role))
				return refuse(problem, "a person's role is not one Axis knows");
			if (credit->key != NULL && !axis_meta_id_valid(provider, credit->key))
				return refuse(problem, "a person's key is not valid");
		}
	}
	if (book->editions != NULL) {
		if (book->editions->len > AXIS_META_BOOK_MAX_EDITIONS)
			return refuse(problem, "it has too many editions");
		for (i = 0; i < book->editions->len; i++) {
			const AxisMetaBookEdition *edition = g_ptr_array_index(book->editions, i);

			if (edition->key == NULL && edition->isbn13 == NULL)
				return refuse(problem, "an edition has neither a key nor an ISBN");
			if (edition->key != NULL && !axis_meta_id_valid(provider, edition->key))
				return refuse(problem, "an edition's key is not valid");
			if (edition->isbn13 != NULL && !axis_meta_isbn13_valid(edition->isbn13))
				return refuse(problem, "an edition's ISBN-13 is not valid");
			if (edition->isbn10 != NULL && !axis_meta_isbn10_valid(edition->isbn10))
				return refuse(problem, "an edition's ISBN-10 is not valid");
			if (edition->asin != NULL && !asin_valid(edition->asin))
				return refuse(problem, "an edition's ASIN is not valid");
			if (!clean_or_null(edition->title, AXIS_META_TITLE_MAX_CHARS) ||
			    !clean_or_null(edition->publisher, AXIS_META_NAME_MAX_CHARS))
				return refuse(problem, "an edition's text is not clean");
			if (edition->language != NULL && !axis_meta_language_valid(edition->language))
				return refuse(problem, "an edition's language is not a language code");
			if (edition->format != NULL && !axis_meta_book_format_valid(edition->format))
				return refuse(problem, "an edition's format is not one Axis knows");
			if ((guint)edition->precision > AXIS_META_DATE_YEAR || !date_at_precision(edition->date,
			        edition->date != NULL ? edition->precision : AXIS_META_DATE_UNKNOWN))
				return refuse(problem, "an edition's date is not a date");
			for (j = 0; j < i; j++) {
				const AxisMetaBookEdition *other = g_ptr_array_index(book->editions, j);

				if ((edition->isbn13 != NULL && g_strcmp0(other->isbn13, edition->isbn13) == 0) ||
				    (edition->key != NULL && g_strcmp0(other->key, edition->key) == 0))
					return refuse(problem, "an edition is listed twice");
			}
		}
	}
	if (book->series != NULL) {
		if (book->series->len > AXIS_META_BOOK_MAX_SERIES)
			return refuse(problem, "it is in too many series");
		for (i = 0; i < book->series->len; i++) {
			const AxisMetaBookSeries *series = g_ptr_array_index(book->series, i);

			if (series->name == NULL || !clean_or_null(series->name, AXIS_META_TITLE_MAX_CHARS))
				return refuse(problem, "a series' name is not clean");
			if (series->key != NULL && !axis_meta_id_valid(provider, series->key))
				return refuse(problem, "a series' key is not valid");
			if (series->position != NULL && !axis_meta_book_position_valid(series->position))
				return refuse(problem, "a place in a series is not one Axis reads");
			if (series->works < -1 || series->works > 100000)
				return refuse(problem, "a series' count of works is out of range");
			if (series->main && (!axis_meta_book_position_whole(series->position) || book->compilation ||
			    book->partial))
				return refuse(problem, "a main book of a series has a place that is not a whole number");
			for (j = 0; j < i; j++) {
				const AxisMetaBookSeries *other = g_ptr_array_index(book->series, j);

				if (series->key != NULL && g_strcmp0(other->key, series->key) == 0)
					return refuse(problem, "a series is listed twice");
			}
		}
	}
	return TRUE;
}

/* ── ISBNs ──────────────────────────────────────────────────────── */

static gboolean
digits(
	const gchar *text,
	guint        n
){
	guint i;

	for (i = 0; i < n; i++) {
		if (!g_ascii_isdigit(text[i]))
			return FALSE;
	}
	return TRUE;
}

static gchar
check13(const gchar *twelve)
{
	guint sum = 0;
	guint i;

	for (i = 0; i < 12; i++)
		sum += (guint)(twelve[i] - '0') * (i % 2 == 0 ? 1 : 3);
	return (gchar)('0' + (10 - sum % 10) % 10);
}

static gchar
check10(const gchar *nine)
{
	guint sum = 0;
	guint i;
	guint rest;

	for (i = 0; i < 9; i++)
		sum += (guint)(nine[i] - '0') * (10 - i);
	rest = (11 - sum % 11) % 11;
	return rest == 10 ? 'X' : (gchar)('0' + rest);
}

gboolean
axis_meta_isbn13_valid(const gchar *isbn)
{
	if (isbn == NULL || strlen(isbn) != 13 || !digits(isbn, 13))
		return FALSE;
	if (strncmp(isbn, "978", 3) != 0 && strncmp(isbn, "979", 3) != 0)
		return FALSE;
	return check13(isbn) == isbn[12];
}

gboolean
axis_meta_isbn10_valid(const gchar *isbn)
{
	if (isbn == NULL || strlen(isbn) != 10 || !digits(isbn, 9))
		return FALSE;
	if (!g_ascii_isdigit(isbn[9]) && isbn[9] != 'X')
		return FALSE;
	return check10(isbn) == isbn[9];
}

gchar *
axis_meta_isbn13_of(const gchar *text)
{
	gchar plain[16];
	guint n = 0;
	guint i;

	if (text == NULL)
		return NULL;
	for (i = 0; text[i] != '\0'; i++) {
		gchar c = text[i];

		if (i >= 40)
			return NULL;
		/* "ISBN", "ISBN-13:", "isbn " in front. */
		if (n == 0 && (c == 'I' || c == 'i') && g_ascii_strncasecmp(text + i, "isbn", 4) == 0) {
			i += 3;
			if (strncmp(text + i + 1, "-13", 3) == 0 || strncmp(text + i + 1, "-10", 3) == 0)
				i += 3;
			continue;
		}
		if (c == ' ' || c == '-' || (c == ':' && n == 0))
			continue;
		if (n >= 13 || !(g_ascii_isdigit(c) || ((c == 'X' || c == 'x') && n == 9)))
			return NULL;
		plain[n++] = c == 'x' ? 'X' : c;
	}
	plain[n] = '\0';
	if (n == 13)
		return axis_meta_isbn13_valid(plain) ? g_strdup(plain) : NULL;
	if (n == 10 && axis_meta_isbn10_valid(plain)) {
		gchar out[14];

		memcpy(out, "978", 3);
		memcpy(out + 3, plain, 9);
		out[12] = check13(out);
		out[13] = '\0';
		return g_strdup(out);
	}
	return NULL;
}

gchar *
axis_meta_isbn10_of(const gchar *isbn13)
{
	gchar out[11];

	if (!axis_meta_isbn13_valid(isbn13) || strncmp(isbn13, "978", 3) != 0)
		return NULL;
	memcpy(out, isbn13 + 3, 9);
	out[9] = check10(out);
	out[10] = '\0';
	return g_strdup(out);
}
