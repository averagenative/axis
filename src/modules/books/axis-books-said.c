/*
 * axis-books-said.c - what files and records say of a book, compared: the
 * family names of authors, languages, and when a file is a second copy of
 * another
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * (add-books-module, design.md section 7, "Which second copy goes by
 * itself".)  Texts only: no database, no file and no provider, so that the
 * fuzz target tests/fuzz/fuzz-books-copy.c reads what decides the removal of
 * a file as it is.
 */

#include "modules/books/axis-books-private.h"

#include <string.h>

#include "disc/axis-disc.h"
#include "meta/axis-meta-book.h"
#include "release/axis-release-book.h"

/* ── Authors ────────────────────────────────────────────────────── */

/* The family name of a person, folded: the last word of the name that is
 * not a suffix ("Ann Example" -> "example"; "Example, Ann" too); %NULL for
 * none. */
static gchar *
family_of(const gchar *name)
{
	static const gchar *const suffixes[] = { "jr", "sr", "ii", "iii", "iv", NULL };
	g_autofree gchar *natural = axis_books_author_natural(name);
	g_autofree gchar *words = axis_books_name_words(natural);
	g_auto(GStrv) parts = NULL;
	gint n;

	if (words == NULL)
		return NULL;
	parts = g_strsplit(words, " ", -1);
	n = (gint)g_strv_length(parts);
	while (n > 1 && g_strv_contains(suffixes, parts[n - 1]))
		n--;
	if (n < 1 || strlen(parts[n - 1]) < 2)
		return NULL;
	return g_strdup(parts[n - 1]);
}

void
axis_books_add_family(
	GPtrArray   *families,
	const gchar *name
){
	g_autofree gchar *family = family_of(name);
	guint i;

	if (family == NULL)
		return;
	for (i = 0; i < families->len; i++) {
		if (strcmp(g_ptr_array_index(families, i), family) == 0)
			return;
	}
	g_ptr_array_add(families, g_steal_pointer(&family));
}

GPtrArray *
axis_books_family_words(const gchar *text)
{
	GPtrArray *found = g_ptr_array_new_with_free_func(g_free);
	g_autofree gchar *words = axis_books_name_words(text);
	g_autofree gchar *spaced = axis_meta_book_words(text);
	g_auto(GStrv) names = NULL;
	g_auto(GStrv) parts = NULL;
	guint i;

	if (words == NULL)
		return found;
	names = g_strsplit(words, " ", -1);
	for (i = 0; names[i] != NULL; i++)
		g_ptr_array_add(found, g_strdup(names[i]));
	/* A hyphen written as a space ("Se ri" for "Se-ri"): two words of the
	 * text joined are the family name. */
	parts = g_strsplit(spaced != NULL ? spaced : "", " ", -1);
	for (i = 0; parts[i] != NULL && parts[i + 1] != NULL; i++)
		g_ptr_array_add(found, g_strconcat(parts[i], parts[i + 1], NULL));
	return found;
}

gboolean
axis_books_words_name_family(
	const GPtrArray *families,
	const GPtrArray *words
){
	guint i;
	guint j;

	for (i = 0; i < families->len; i++) {
		for (j = 0; j < words->len; j++) {
			if (strcmp(g_ptr_array_index(families, i), g_ptr_array_index(words, j)) == 0)
				return TRUE;
		}
	}
	return FALSE;
}

/* Whether one of @families is a word of @text (folded). */
gboolean
axis_books_names_family(
	const GPtrArray *families,
	const gchar     *text
){
	g_autoptr(GPtrArray) words = axis_books_family_words(text);

	return axis_books_words_name_family(families, words);
}

/* ── Languages ──────────────────────────────────────────────────── */

/* An edition's language (ISO 639, two or three letters) as two letters, for
 * the profile's languages. */
const gchar *
axis_books_language_two(const gchar *code)
{
	static const struct
	{
		const gchar *three;
		const gchar *two;
	} codes[] = {
		{ "eng", "en" }, { "ger", "de" }, { "deu", "de" }, { "fre", "fr" }, { "fra", "fr" }, { "spa", "es" },
		{ "ita", "it" }, { "dut", "nl" }, { "nld", "nl" }, { "por", "pt" }, { "rus", "ru" }, { "pol", "pl" },
		{ "swe", "sv" }, { "dan", "da" }, { "nor", "no" }, { "fin", "fi" }, { "jpn", "ja" }, { "chi", "zh" },
		{ "zho", "zh" }, { "kor", "ko" }, { "cze", "cs" }, { "ces", "cs" }, { "hun", "hu" }, { "tur", "tr" },
		{ "gre", "el" }, { "ell", "el" }
	};
	guint i;

	if (code == NULL || strlen(code) == 2)
		return code;
	for (i = 0; i < G_N_ELEMENTS(codes); i++) {
		if (strcmp(codes[i].three, code) == 0)
			return codes[i].two;
	}
	return code;
}

/* The language a file gives ("en", "en-US", "eng", "English") as its ISO
 * 639-1 code, or %NULL when Axis does not know it: "und" (undetermined),
 * "mul", an empty or odd tag ("English (US)", "x-1"), a code or a name of
 * none of its tables.  Such a language is taken as not stated. */
gchar *
axis_books_language_of(const gchar *said)
{
	g_autofree gchar *lower = NULL;
	const gchar *code;
	gchar *cut;
	gsize n;
	gsize i;

	if (said == NULL)
		return NULL;
	lower = g_ascii_strdown(said, -1);
	g_strstrip(lower);
	/* "en-GB", "pt_BR": the language before its region. */
	cut = strpbrk(lower, "-_");
	if (cut != NULL)
		*cut = '\0';
	n = strlen(lower);
	for (i = 0; i < n; i++) {
		if (!g_ascii_isalpha(lower[i]))
			return NULL;
	}
	/* Two letters: a code of ISO 639-1 (the table of the languages discs
	 * name, which has all of them). */
	if (n == 2)
		return axis_disc_language_code(lower) != NULL ? g_strdup(lower) : NULL;
	/* Three: the codes of an edition's language. */
	if (n == 3) {
		code = axis_books_language_two(lower);
		if (code != NULL && strlen(code) == 2)
			return g_strdup(code);
	}
	/* A language's name, or a three-letter code, as a release's name gives
	 * it ("english", "deutsch", "ger"). */
	code = axis_release_book_language(lower);
	return code != NULL ? g_strdup(code) : NULL;
}

/* ── A second copy ──────────────────────────────────────────────── */

/* The language that @said names, to tell one from another: its code; a
 * three-letter code that Axis has no other name for as it is ("gsw"); %NULL
 * for none, one not determined ("und") and what is no code. */
static gchar *
language_key(const gchar *said)
{
	static const gchar *const none[] = { "und", "mul", "mis", "zxx", "unk", NULL };
	g_autofree gchar *code = axis_books_language_of(said);
	g_autofree gchar *lower = NULL;
	gsize i;

	if (code != NULL || said == NULL)
		return g_steal_pointer(&code);
	lower = g_strstrip(g_ascii_strdown(said, -1));
	lower[strcspn(lower, "-_")] = '\0';
	for (i = 0; g_ascii_isalpha(lower[i]); i++)
		;
	return i == 3 && lower[i] == '\0' && !g_strv_contains(none, lower) ? g_steal_pointer(&lower) : NULL;
}

gboolean
axis_books_language_differs(
	const gchar *said,
	const gchar *other
){
	g_autofree gchar *a = language_key(said);
	g_autofree gchar *b = language_key(other);

	return a != NULL && b != NULL && strcmp(a, b) != 0;
}

/* Whether @title, what a file gives as its title, names no book: what a
 * program writes when it was told none. */
static gboolean
names_nothing(const gchar *title)
{
	static const gchar *const none[] = { "unknown", "unknown title", "untitled", "no title", "title", "document", "book",
		"ebook", "n a", "none", NULL };
	g_autofree gchar *words = title != NULL ? axis_meta_book_words(title) : NULL;

	return words == NULL || words[0] == '\0' || g_strv_contains(none, words);
}

AxisBooksCopy
axis_books_copy_of(
	const AxisBooksCopySaid *copy,
	const AxisBooksCopySaid *own,
	const gchar             *title,
	const gchar             *subtitle,
	const GPtrArray         *families
){
	if (names_nothing(copy->title) || axis_books_no_author(copy->authors))
		return AXIS_BOOKS_COPY_SAYS_NOTHING;
	if (!axis_books_names_family(families, copy->authors))
		return AXIS_BOOKS_COPY_AUTHOR;
	if (names_nothing(own->title))
		return AXIS_BOOKS_COPY_OWN_SILENT;
	if (!axis_books_title_same(copy->title, own->title)) {
		g_autofree gchar *whole = title != NULL && subtitle != NULL && subtitle[0] != '\0' ?
			g_strdup_printf("%s: %s", title, subtitle) : g_strdup(title);

		/* The copy gives the book's title with its subtitle, and the book's
		 * file gives it without: the subtitle is the book's own, and neither
		 * file is of another book.  (A file that gives any other title may be
		 * another book, that Axis took for this one.) */
		if (!axis_books_title_same(copy->title, whole) || !axis_books_title_same(own->title, title))
			return AXIS_BOOKS_COPY_TITLE;
	}
	if (axis_books_language_differs(copy->language, own->language))
		return AXIS_BOOKS_COPY_LANGUAGE;
	return AXIS_BOOKS_COPY_YES;
}

/* How a format's length is counted (axis_book_file_inside()): an EPUB's by
 * the characters of its text, the MOBI family's by the length of its text in
 * its PalmDOC header; none is told of a PDF. */
static guint
counted_as(AxisBookFormat format)
{
	switch (format) {
	case AXIS_BOOK_FORMAT_EPUB:
	case AXIS_BOOK_FORMAT_KEPUB:
		return 1;
	case AXIS_BOOK_FORMAT_MOBI:
	case AXIS_BOOK_FORMAT_AZW:
	case AXIS_BOOK_FORMAT_AZW3:
		return 2;
	default:
		return 0;
	}
}

gboolean
axis_books_copy_longer(
	AxisBookFormat format,
	guint          pages,
	AxisBookFormat own_format,
	guint          own_pages
){
	if (pages == 0 || own_pages == 0 || counted_as(format) == 0 || counted_as(format) != counted_as(own_format))
		return FALSE;
	return 4 * (guint64)pages > 5 * (guint64)own_pages;
}
