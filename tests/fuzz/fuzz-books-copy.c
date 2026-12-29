/*
 * fuzz-books-copy.c - libFuzzer target for the rule of a second copy of a
 * book, and the matcher's reading of titles that it rests on
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * (add-books-module, tasks 12.8 and 12.10; attack on Books, part A, findings
 * 1 and 6; design.md section 7, "Which second copy goes by itself".)  What
 * decides that a file of a person's import folder is a second copy of a book,
 * and so goes to the recycle folder by itself (axis_books_copy_of() and
 * axis_books_copy_longer(), axis-books-said.c), reads titles, authors and
 * languages that a stranger wrote.  The input is what two files say of
 * themselves and the book's record, one line each:
 *
 *   the copy's title, its authors, its language,
 *   the book's file's title, its language,
 *   the book's title, its subtitle,
 *   "<copy's format> <pages> <book file's format> <pages>"
 *
 * (an empty line is a text that is not given, and a missing line too).
 * Whatever they are, nothing crashes, reads outside them or takes long, and
 * what may go by itself is the book, and says the same title, no other part
 * and no other language:
 *
 *  - it gives a title and an author of its own, and an author is one of the
 *    book's;
 *  - its title fits the title of the book's file, or the book's title with
 *    its subtitle, by the match's rule too (axis_books_title_fits()), and has
 *    the same numbers as that one, in the same order (no other part, volume
 *    or year);
 *  - its words are that one's but for an article and a publisher's label
 *    (no bracket, series or subtitle that only one side has);
 *  - two languages that Axis knows (axis_books_language_of()) are the same
 *    one;
 *  - it is not more than a quarter longer than the book's file, when the two
 *    lengths are counted in the same way;
 *  - the same reading twice gives the same verdict, and the rule never says
 *    yes where the match's own rule says that the titles do not fit.
 *
 * And of the matcher's readings of titles (axis-books-match.c): a title
 * fits another both ways, and the texts it makes are valid UTF-8.
 *
 * The module's files are linked whole: the few calls they make into the
 * database and the metadata layer, which no function this target calls
 * reaches, are stood in for below and abort.
 *
 * Seeds (tests/fuzz/corpus/fuzz-books-copy): the table of the attack's
 * finding 1 (each file that was taken for a second copy of "The Saltmere
 * Ledger" and waits now), the omnibus of its finding 3 (whose record was
 * the novel's), a longer copy, one that says nothing and one by another
 * author ("waits-"); and the shapes that still go by themselves ("goes-").
 * Two more are slow for a reading that starts anew at every place where a
 * title may be parted ("slow-"): titles of "a and a", and of slashes.
 * Each "waits-" seed stops a rule that lets a copy go when its title fits
 * the book's file's or the book's by the match, as the clean-up's did.
 */

#include <glib.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "db/axis-db-conn.h"
#include "db/axis-db-result.h"
#include "meta/axis-meta.h"
#include "meta/axis-meta-book.h"
#include "modules/books/axis-books-private.h"
#include "release/axis-release.h"

int
LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

#define BOUND_US (2 * G_USEC_PER_SEC)
#define COPY_MAX_INPUT 4096

#define FAIL(why, a, b) do { \
	fprintf(stderr, "fuzz-books-copy: %s: \"%s\" and \"%s\"\n", why, (a) != NULL ? (a) : "(none)", \
		(b) != NULL ? (b) : "(none)"); \
	abort(); \
} while (0)

/* ── What the module's files call, that this target never reaches ── */

#define NEVER() do { fprintf(stderr, "fuzz-books-copy: %s was called\n", G_STRFUNC); abort(); } while (0)

gboolean
axis_db_conn_exec(AxisDbConn *self, const gchar *sql, guint n_params, const gchar *const *params,
	AxisDbResult **result, GError **error)
{
	(void)self; (void)sql; (void)n_params; (void)params; (void)result; (void)error;
	NEVER();
	return FALSE;
}

void
axis_db_result_free(AxisDbResult *self)
{
	if (self != NULL)
		NEVER();
}

guint
axis_db_result_get_n_rows(AxisDbResult *self)
{
	(void)self;
	NEVER();
	return 0;
}

const gchar *
axis_db_result_get_text(AxisDbResult *self, guint row, guint column)
{
	(void)self; (void)row; (void)column;
	NEVER();
	return NULL;
}

gboolean
axis_db_result_get_int64(AxisDbResult *self, guint row, guint column, gint64 *value)
{
	(void)self; (void)row; (void)column; (void)value;
	NEVER();
	return FALSE;
}

gboolean
axis_db_result_get_boolean(AxisDbResult *self, guint row, guint column, gboolean *value)
{
	(void)self; (void)row; (void)column; (void)value;
	NEVER();
	return FALSE;
}

gboolean
axis_meta_search(AxisMeta *self, const gchar *provider, AxisMetaKind kind, const gchar *text, gint year,
	guint wait_ms, AxisMetaSearchAnswer *answer, GError **error)
{
	(void)self; (void)provider; (void)kind; (void)text; (void)year; (void)wait_ms; (void)answer; (void)error;
	NEVER();
	return FALSE;
}

gboolean
axis_meta_find(AxisMeta *self, const gchar *provider, AxisMetaKind kind, const gchar *scheme, const gchar *value,
	guint wait_ms, AxisMetaSearchAnswer *answer, GError **error)
{
	(void)self; (void)provider; (void)kind; (void)scheme; (void)value; (void)wait_ms; (void)answer; (void)error;
	NEVER();
	return FALSE;
}

gboolean
axis_meta_find_book_by_isbn(AxisMeta *self, const gchar *isbn, gint64 *title_id, GError **error)
{
	(void)self; (void)isbn; (void)title_id; (void)error;
	NEVER();
	return FALSE;
}

void
axis_meta_search_answer_clear(AxisMetaSearchAnswer *answer)
{
	(void)answer;
	NEVER();
}

/* ── The checks ─────────────────────────────────────────────────── */

/* @title without its apostrophes ("Reader's" is "Readers"), which no title
 * is told from another by. */
static gchar *
without_apostrophes(const gchar *title)
{
	GString *out = g_string_new(NULL);
	const gchar *p;

	for (p = title; *p != '\0'; p = g_utf8_next_char(p)) {
		gunichar c = g_utf8_get_char(p);

		if (c != '\'' && c != '`' && c != 0x2018 && c != 0x2019 && c != 0x02bc)
			g_string_append_unichar(out, c);
	}
	return g_string_free(out, FALSE);
}

/* The words of @title (axis_meta_book_words()) that are neither an article
 * nor one of a publisher's label, each once, in @words; and its numbers, in
 * their order, in @numbers: a word that is a number by the release titles'
 * own key ("2", "II"), as that key. */
static void
words_of(
	const gchar  *title,
	GPtrArray   **words,
	GString     **numbers
){
	static const gchar *const passed[] = { "the", "a", "an", "novel", "novella", "thriller", "memoir", "mystery",
		"romance", "and", NULL };
	g_autofree gchar *plain = without_apostrophes(title);
	g_autofree gchar *split = axis_meta_book_words(plain);
	g_auto(GStrv) parts = g_strsplit(split != NULL ? split : "", " ", -1);
	guint i;

	*words = g_ptr_array_new_with_free_func(g_free);
	*numbers = g_string_new(NULL);
	for (i = 0; parts[i] != NULL; i++) {
		g_autofree gchar *key = parts[i][0] != '\0' ? axis_release_title_key(parts[i]) : NULL;
		gboolean had = FALSE;
		guint j;

		if (key != NULL && key[0] != '\0' && strspn(key, "0123456789") == strlen(key)) {
			g_string_append_printf(*numbers, "%s%s", (*numbers)->len > 0 ? " " : "", key);
			continue;
		}
		if (parts[i][0] == '\0' || g_strv_contains(passed, parts[i]))
			continue;
		for (j = 0; j < (*words)->len && !had; j++)
			had = strcmp(g_ptr_array_index(*words, j), parts[i]) == 0;
		if (!had)
			g_ptr_array_add(*words, g_strdup(parts[i]));
	}
}

/* Whether every word of @a is one of @b's. */
static gboolean
words_within(
	const GPtrArray *a,
	const GPtrArray *b
){
	guint i;
	guint j;

	for (i = 0; i < a->len; i++) {
		gboolean found = FALSE;

		for (j = 0; j < b->len && !found; j++)
			found = strcmp(g_ptr_array_index(a, i), g_ptr_array_index(b, j)) == 0;
		if (!found)
			return FALSE;
	}
	return TRUE;
}

/* What makes a copy of @title the very title @other: the same numbers in the
 * same order, and the same words but for an article and a label. */
static void
check_same(
	const gchar *title,
	const gchar *other
){
	g_autoptr(GPtrArray) words = NULL;
	g_autoptr(GPtrArray) other_words = NULL;
	GString *numbers = NULL;
	GString *other_numbers = NULL;
	gboolean same_numbers;

	if (!axis_books_title_fits(title, other))
		FAIL("a copy goes whose title the match does not fit", title, other);
	words_of(title, &words, &numbers);
	words_of(other, &other_words, &other_numbers);
	same_numbers = strcmp(numbers->str, other_numbers->str) == 0;
	g_string_free(numbers, TRUE);
	g_string_free(other_numbers, TRUE);
	if (!same_numbers)
		FAIL("a copy goes whose title has other numbers (another part, volume or year)", title, other);
	if (!words_within(words, other_words) || !words_within(other_words, words))
		FAIL("a copy goes whose title has words that the other's has not", title, other);
}


/* How a format's length is counted: 1 for the EPUB family, 2 for the MOBI
 * family, 0 for one whose length is not told. */
static guint
counted(AxisBookFormat format)
{
	if (format == AXIS_BOOK_FORMAT_EPUB || format == AXIS_BOOK_FORMAT_KEPUB)
		return 1;
	if (format == AXIS_BOOK_FORMAT_MOBI || format == AXIS_BOOK_FORMAT_AZW || format == AXIS_BOOK_FORMAT_AZW3)
		return 2;
	return 0;
}

static gboolean
format_of(
	const gchar    *word,
	AxisBookFormat *format
){
	*format = AXIS_BOOK_FORMAT_NONE;
	return word != NULL && axis_book_format_from_name(word, format);
}

/* The line @n of @lines, %NULL when it is empty or missing. */
static const gchar *
line(
	gchar **lines,
	guint   n
){
	guint i;

	for (i = 0; i < n && lines[i] != NULL; i++)
		;
	return i == n && lines[n] != NULL && lines[n][0] != '\0' ? lines[n] : NULL;
}

/* The texts that the matcher makes of a title: valid UTF-8, and a title fits
 * another both ways. */
static void
check_matcher(
	const gchar *title,
	const gchar *other
){
	g_autofree gchar *clean = axis_books_clean_title(title, other);
	g_autofree gchar *bare = axis_books_bare_title(title);
	g_autofree gchar *label = axis_books_without_label(title);
	g_autofree gchar *series = axis_books_title_after_series(title);
	g_autofree gchar *key = axis_books_title_key(title);

	if ((clean != NULL && !g_utf8_validate(clean, -1, NULL)) || (bare != NULL && !g_utf8_validate(bare, -1, NULL)) ||
	    (label != NULL && !g_utf8_validate(label, -1, NULL)) || (series != NULL && !g_utf8_validate(series, -1, NULL)) ||
	    (key != NULL && !g_utf8_validate(key, -1, NULL)))
		FAIL("the matcher made a text that is not UTF-8", title, other);
	if (axis_books_title_fits(title, other) != axis_books_title_fits(other, title))
		FAIL("a title fits another one way only", title, other);
	if (axis_books_title_same(title, other) != axis_books_title_same(other, title))
		FAIL("a title is the same as another one way only", title, other);
	if (axis_books_title_same(title, other) && !axis_books_title_fits(title, other))
		FAIL("two titles are the same and do not fit", title, other);
	(void)axis_books_title_pair(title, other);
	(void)axis_books_title_slip(title, other);
	(void)axis_books_title_ends_with(title, other);
}

int
LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
	g_autofree gchar *text = NULL;
	g_auto(GStrv) lines = NULL;
	g_auto(GStrv) sizes = NULL;
	g_autoptr(GPtrArray) families = NULL;
	g_autofree gchar *whole = NULL;
	AxisBooksCopySaid copy;
	AxisBooksCopySaid own;
	AxisBookFormat format = AXIS_BOOK_FORMAT_NONE;
	AxisBookFormat own_format = AXIS_BOOK_FORMAT_NONE;
	AxisBooksCopy is;
	AxisBooksCopy again;
	const gchar *title;
	const gchar *subtitle;
	guint pages = 0;
	guint own_pages = 0;
	gint64 began;

	if (size > COPY_MAX_INPUT)
		return 0;
	/* (A file's texts are UTF-8 when they are kept: book_file's checks.) */
	text = g_utf8_make_valid((const gchar *)data, (gssize)size);
	lines = g_strsplit(text, "\n", 9);
	copy.title = line(lines, 0);
	copy.authors = line(lines, 1);
	copy.language = line(lines, 2);
	own.title = line(lines, 3);
	own.authors = "Ann Example";
	own.language = line(lines, 4);
	title = line(lines, 5);
	subtitle = line(lines, 6);
	sizes = g_strsplit(line(lines, 7) != NULL ? line(lines, 7) : "", " ", 5);
	if (g_strv_length(sizes) >= 4) {
		(void)format_of(sizes[0], &format);
		pages = (guint)MIN(g_ascii_strtoull(sizes[1], NULL, 10), 100000);
		(void)format_of(sizes[2], &own_format);
		own_pages = (guint)MIN(g_ascii_strtoull(sizes[3], NULL, 10), 100000);
	}
	families = g_ptr_array_new_with_free_func(g_free);
	axis_books_add_family(families, "Ann Example");
	axis_books_add_family(families, "Bo Sample");

	began = g_get_monotonic_time();
	is = axis_books_copy_of(&copy, &own, title, subtitle, families);
	again = axis_books_copy_of(&copy, &own, title, subtitle, families);
	if (is != again)
		FAIL("two readings, two verdicts", copy.title, own.title);
	(void)axis_books_name_tells_other(copy.title, title);
	if (copy.title != NULL && own.title != NULL)
		check_matcher(copy.title, own.title);
	if (g_get_monotonic_time() - began > BOUND_US)
		FAIL("the rule took too long", copy.title, own.title);
	/* (As the import folder asks it: the length only of a copy that the
	 * texts make one.) */
	if (is != AXIS_BOOKS_COPY_YES || axis_books_copy_longer(format, pages, own_format, own_pages))
		return 0;
	if (pages > 0 && own_pages > 0 && counted(format) != 0 && counted(format) == counted(own_format) &&
	    4 * (guint64)pages > 5 * (guint64)own_pages)
		FAIL("a copy goes that is clearly longer than the book's file", sizes[1], sizes[3]);

	/* What may go by itself. */
	if (copy.title == NULL || copy.authors == NULL || own.title == NULL)
		FAIL("a copy goes that gives no title or no author of its own", copy.title, copy.authors);
	if (axis_books_no_author(copy.authors) || !axis_books_names_family(families, copy.authors))
		FAIL("a copy goes none of whose authors is the book's", copy.authors, "Ann Example; Bo Sample");
	whole = title != NULL && subtitle != NULL ? g_strdup_printf("%s: %s", title, subtitle) : NULL;
	if (axis_books_title_same(copy.title, own.title))
		check_same(copy.title, own.title);
	else if (whole != NULL && axis_books_title_same(copy.title, whole) && axis_books_title_same(own.title, title))
		check_same(copy.title, whole);
	else
		FAIL("a copy goes whose title is neither its book's file's nor its book's", copy.title, own.title);
	if (axis_books_language_differs(copy.language, own.language))
		FAIL("a copy goes in another language", copy.language, own.language);
	{
		g_autofree gchar *a = axis_books_language_of(copy.language);
		g_autofree gchar *b = axis_books_language_of(own.language);

		if (a != NULL && b != NULL && strcmp(a, b) != 0)
			FAIL("a copy goes in another language", copy.language, own.language);
	}
	return 0;
}
