/*
 * axis-books-match.c - which work a book file is, from what it says of
 * itself: the one matcher of the import folder, of identification and of
 * the Calibre library
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * (add-books-module, stage 3, design.md section 7.)  What a file says of
 * itself (its title, its authors, its first ISBN, and in a Calibre library
 * its other identifiers), its own name and the names of the folders it is in
 * are matched to a work, in this order: an ISBN of an edition of the work
 * (the store's, else the provider's), when the work is the one the file says
 * it is; then another identifier the store knows; then its title and
 * authors, which only one work may fit, or one that has exactly its title
 * and author; then its own name, and then its folders' names.  A name never
 * overrides what the file says: it is taken by itself only when the file
 * gives no title, or one that is only the series and the number that the
 * name gives too, and only for exactly its title and author.  A work that
 * comes close (a slip of the pen, two novels in one file, a name that says
 * another title) is offered to a person, never taken.  Built for the import
 * folder (axis-books-import-folder.c), and used by identification and the
 * Calibre library by the same rules ("Hold and ask": a clean candidate
 * only, never a guess).
 */

#include "modules/books/axis-books-private.h"

#include <string.h>

#include "library/axis-library-name.h"
#include "meta/axis-meta-book.h"
#include "release/axis-release-book.h"

/* The most lookups made for a file beyond those of its own words and its
 * folders' names (design.md, "The name of the file"). */
#define MORE_LOOKUPS 2
/* The longest title, in bytes, that is read as the titles of two books. */
#define PAIR_MAX 400

static gchar *
int_text(gint64 value)
{
	return g_strdup_printf("%" G_GINT64_FORMAT, value);
}

gchar *
axis_books_cut_text(
	const gchar *text,
	glong        max
){
	g_autofree gchar *valid = NULL;

	if (text == NULL)
		return NULL;
	valid = g_utf8_make_valid(text, -1);
	if (g_utf8_strlen(valid, -1) <= max)
		return g_steal_pointer(&valid);
	return g_utf8_substring(valid, 0, max);
}

/* The family names of the authors of the work @title_id that the store
 * keeps, and those of @extra's credits (nullable: an answer's work). */
static gboolean
work_families(
	AxisDbConn           *conn,
	gint64                title_id,
	const AxisMetaTitle  *extra,
	GPtrArray            *families,
	GError              **error
){
	g_autoptr(AxisDbResult) credits = NULL;
	g_autofree gchar *title_text = int_text(title_id);
	const gchar *params[1];
	guint k;

	params[0] = title_text;
	if (!axis_db_conn_exec(conn, "SELECT a.name FROM meta_book_credit c JOIN meta_book_author a"
	        " ON a.id = c.author_id WHERE c.title_id = $1::bigint AND c.role = 'author' ORDER BY c.position"
	        " LIMIT 20", 1, params, &credits, error))
		return FALSE;
	for (k = 0; k < axis_db_result_get_n_rows(credits); k++)
		axis_books_add_family(families, axis_db_result_get_text(credits, k, 0));
	if (extra != NULL && extra->book != NULL && extra->book->credits != NULL) {
		for (k = 0; k < extra->book->credits->len; k++)
			axis_books_add_family(families, ((const AxisMetaBookCredit *)g_ptr_array_index(extra->book->credits,
				k))->name);
	}
	return TRUE;
}

/* @text without a leading English article ("The", "A", "An") when words
 * follow it: "The Diamond Age" is "Diamond Age". */
static const gchar *
without_article(const gchar *text)
{
	static const gchar *const articles[] = { "the ", "a ", "an " };
	const gchar *p = text;
	guint i;

	while (*p == ' ' || *p == '\t')
		p++;
	for (i = 0; i < G_N_ELEMENTS(articles); i++) {
		gsize n = strlen(articles[i]);
		const gchar *rest;

		if (g_ascii_strncasecmp(p, articles[i], n) != 0)
			continue;
		for (rest = p + n; *rest == ' ' || *rest == '\t'; rest++)
			;
		if (*rest != '\0' && *rest != ':')
			return rest;
	}
	return p;
}

/* @text (@length bytes, -1: all) without a leading article, or one written
 * after it: "Quiet Orchard, The" is "Quiet Orchard". */
static gchar *
without_articles(
	const gchar *text,
	gssize       length
){
	static const gchar *const articles[] = { ", the", ", an", ", a" };
	g_autofree gchar *part = g_strchomp(length < 0 ? g_strdup(text) : g_strndup(text, (gsize)length));
	gsize n = strlen(part);
	guint i;

	for (i = 0; i < G_N_ELEMENTS(articles); i++) {
		gsize a = strlen(articles[i]);

		if (n > a && g_ascii_strcasecmp(part + n - a, articles[i]) == 0) {
			part[n - a] = '\0';
			break;
		}
	}
	return g_strdup(without_article(part));
}

/* The key of @text (@length bytes, -1: all) without its article; %NULL when
 * it folds to nothing. */
static gchar *
part_key(
	const gchar *text,
	gssize       length
){
	g_autofree gchar *part = without_articles(text, length);
	gchar *key = axis_release_title_key(part);

	if (key != NULL && key[0] == '\0')
		g_clear_pointer(&key, g_free);
	return key;
}

/* @text without leading and trailing white space and the separators ";",
 * "," and "&" (Calibre leaves them after an author's name). */
static gchar *
trim_name(const gchar *text)
{
	g_autofree gchar *copy = g_strdup(text != NULL ? text : "");
	gchar *start = copy;
	gsize n;

	while (*start == ';' || *start == ',' || *start == '&' || g_ascii_isspace(*start))
		start++;
	n = strlen(start);
	while (n > 0 && (start[n - 1] == ';' || start[n - 1] == ',' || start[n - 1] == '&' ||
	        g_ascii_isspace(start[n - 1])))
		n--;
	return g_strndup(start, n);
}

/* The words that say a group is a note of the edition (edition_note()):
 * no name of a series either.  A sample, an excerpt or a preview is not
 * one: it is another book than the whole. */
static const gchar *const edition_words[] = { "bonus", "edition", "unabridged", "abridged", "annotated",
	"illustrated", "anniversary", "deluxe", "expanded", "uncut", NULL };

/* Whether the group @inside (the text between a title's trailing brackets)
 * names a series: one of the words "series", "trilogy", "duology", "cycle",
 * "saga", "chronicles", "sequence", "quartet"; or a name with a position
 * ("Saltmere 3", "Saltmere3", "Saltmere #3", "Saltmere Bk 3"); or a year
 * alone ("2019").
 * A position alone ("Book 3", "#3", "No. 3", "Part 2", "Vol 1", "3")
 * stays: it tells one volume of a title from another, which are two books;
 * so does one with the words of an edition's note only ("Deluxe Edition,
 * Part 2"). */
static gboolean
names_position(const gchar *inside)
{
	static const gchar *const words[] = { "series", "trilogy", "duology", "cycle", "saga", "chronicles", "sequence",
		"quartet", NULL };
	static const gchar *const marks[] = { "book", "bk", "vol", "volume", "part", "no", "number", "of", NULL };
	g_autofree gchar *lower = g_ascii_strdown(inside, -1);
	g_auto(GStrv) tokens = NULL;
	gboolean position = FALSE;
	gboolean name = FALSE;
	guint n;
	guint i;

	for (i = 0; lower[i] != '\0'; i++) {
		if (lower[i] == ',' || lower[i] == ';' || lower[i] == '.' || lower[i] == ':' || lower[i] == '-')
			lower[i] = ' ';
	}
	tokens = g_strsplit_set(lower, " \t", -1);
	n = 0;
	for (i = 0; tokens[i] != NULL; i++) {
		if (tokens[i][0] != '\0')
			tokens[n++] = tokens[i];
		else
			g_free(tokens[i]);
	}
	tokens[n] = NULL;
	/* A year alone: four digits from 1400 to 2199. */
	if (n == 1 && strlen(tokens[0]) == 4 && strspn(tokens[0], "0123456789") == 4 &&
	        (tokens[0][0] == '1' ? tokens[0][1] >= '4' : tokens[0][0] == '2' && tokens[0][1] <= '1'))
		return TRUE;
	for (i = 0; i < n; i++) {
		if (g_strv_contains(words, tokens[i]))
			return TRUE;
		/* "Saltmere3" is a name with its position; "vol2" is a position. */
		gsize letters = strcspn(tokens[i], "0123456789");
		gsize digits = strspn(tokens[i] + letters, "0123456789");

		if ((tokens[i][0] == '#' && g_ascii_isdigit(tokens[i][1])) || g_ascii_isdigit(tokens[i][0]))
			position = TRUE;
		else if (letters > 0 && digits > 0 && tokens[i][letters + digits] == '\0') {
			g_autofree gchar *word = g_strndup(tokens[i], letters);

			position = TRUE;
			name = name || (letters > 2 && !g_strv_contains(marks, word) && !g_strv_contains(edition_words, word));
		} else if (!g_strv_contains(marks, tokens[i]) && !g_strv_contains(edition_words, tokens[i]))
			name = TRUE;
	}
	return position && name;
}

/* The words of @inside, folded to lower case: letters and digits (and
 * any byte past ASCII) run together, all else parts them. */
static GStrv
note_words(const gchar *inside)
{
	g_autoptr(GPtrArray) words = g_ptr_array_new_with_free_func(g_free);
	g_autofree gchar *lower = g_ascii_strdown(inside, -1);
	const gchar *p = lower;

	while (*p != '\0') {
		const gchar *start;

		while (*p != '\0' && !g_ascii_isalnum(*p) && (guchar)*p < 0x80 && *p != '#')
			p++;
		start = p;
		while (*p != '\0' && (g_ascii_isalnum(*p) || (guchar)*p >= 0x80 || (p == start && *p == '#')))
			p++;
		if (p > start)
			g_ptr_array_add(words, g_strndup(start, (gsize)(p - start)));
	}
	g_ptr_array_add(words, NULL);
	return (GStrv)g_ptr_array_free(g_steal_pointer(&words), FALSE);
}

/* The number below a hundred that the one English word @word is ("seven",
 * "nineteen", "thirty"); 0 for none. */
static guint
small_number(const gchar *word)
{
	static const gchar *const words[] = { "one", "two", "three", "four", "five", "six", "seven", "eight", "nine", "ten",
		"eleven", "twelve", "thirteen", "fourteen", "fifteen", "sixteen", "seventeen", "eighteen", "nineteen", "twenty",
		"thirty", "forty", "fifty", "sixty", "seventy", "eighty", "ninety" };
	guint i;

	for (i = 0; word != NULL && i < G_N_ELEMENTS(words); i++) {
		if (strcmp(word, words[i]) == 0)
			return i < 20 ? i + 1 : 10 * (i - 17);
	}
	return 0;
}

/* The number below a hundred at *@at of @words ("thirty", "one"), with *@at
 * moved past it; 0 for none.  @joined: an "and" may come before it. */
static guint
below_hundred(
	GStrv     words,
	guint    *at,
	gboolean  joined
){
	guint from = *at + (joined && g_strcmp0(words[*at], "and") == 0 ? 1 : 0);
	guint value = small_number(words[from]);
	guint unit = value >= 20 ? small_number(words[from + 1]) : 0;

	if (value == 0)
		return 0;
	unit = unit < 10 ? unit : 0;
	*at = from + (unit > 0 ? 2 : 1);
	return value + unit;
}

/*
 * The number that @title is, in digits ("1931") or in English words, as a
 * cardinal ("Three Hundred and Six", "Two Thousand and One") or as a year is
 * said ("Nineteen Thirty-One", "Nineteen Oh One", "Nineteen Hundred"); 0 for
 * a title that is anything more or anything else.
 */
static guint
title_number(const gchar *title)
{
	g_auto(GStrv) words = title != NULL ? note_words(without_article(title)) : NULL;
	guint at = 0;
	guint value;

	if (words == NULL || words[0] == NULL)
		return 0;
	if (words[1] == NULL && words[0][0] != '0' && strlen(words[0]) <= 6 &&
	    words[0][strspn(words[0], "0123456789")] == '\0')
		return (guint)g_ascii_strtoull(words[0], NULL, 10);
	value = below_hundred(words, &at, FALSE);
	if (value == 0)
		return 0;
	if ((value < 10 || (value > 10 && value < 20)) && g_strcmp0(words[at], "hundred") == 0) {
		at++;
		value = 100 * value + below_hundred(words, &at, TRUE);
	} else if (value >= 10 && value <= 21 && words[at] != NULL && small_number(words[at]) >= 10) {
		value = 100 * value + below_hundred(words, &at, FALSE);
	} else if (value >= 10 && value <= 21 && g_strcmp0(words[at], "oh") == 0 && small_number(words[at + 1]) > 0 &&
	           small_number(words[at + 1]) < 10) {
		value = 100 * value + small_number(words[at + 1]);
		at += 2;
	}
	if (value < 1000 && g_strcmp0(words[at], "thousand") == 0) {
		guint rest;

		at++;
		rest = below_hundred(words, &at, TRUE);
		if (rest > 0 && rest < 10 && g_strcmp0(words[at], "hundred") == 0) {
			at++;
			rest = 100 * rest + below_hundred(words, &at, TRUE);
		}
		value = 1000 * value + rest;
	}
	return words[at] == NULL ? value : 0;
}

/* @value (1 to 99) in words, appended to @text: "Thirty-One". */
static void
append_small(
	GString *text,
	guint    value
){
	static const gchar *const words[] = { "One", "Two", "Three", "Four", "Five", "Six", "Seven", "Eight", "Nine", "Ten",
		"Eleven", "Twelve", "Thirteen", "Fourteen", "Fifteen", "Sixteen", "Seventeen", "Eighteen", "Nineteen" };
	static const gchar *const tens[] = { "Twenty", "Thirty", "Forty", "Fifty", "Sixty", "Seventy", "Eighty", "Ninety" };

	if (value < 20) {
		g_string_append(text, words[value - 1]);
		return;
	}
	g_string_append(text, tens[value / 10 - 2]);
	if (value % 10 > 0)
		g_string_append_printf(text, "-%s", words[value % 10 - 1]);
}

/* @value in words, as a title has it: a year as it is said ("Nineteen
 * Thirty-One"), any other number as a cardinal; %NULL above 9999. */
static gchar *
number_words(guint value)
{
	g_autoptr(GString) text = g_string_new(NULL);
	guint rest = value % 100;

	if (value == 0 || value > 9999)
		return NULL;
	if (value >= 1100 && value < 2100 && value / 100 != 20) {
		append_small(text, value / 100);
		g_string_append(text, rest == 0 ? " Hundred" : rest < 10 ? " Hundred and " : " ");
	} else if (value >= 2010 && value < 2100) {
		g_string_append(text, "Twenty ");
	} else {
		if (value >= 1000) {
			append_small(text, value / 1000);
			g_string_append(text, " Thousand");
		}
		if (value % 1000 >= 100) {
			g_string_append(text, text->len > 0 ? " " : "");
			append_small(text, value % 1000 / 100);
			g_string_append(text, " Hundred");
		}
		if (rest > 0)
			g_string_append(text, text->len > 0 ? " and " : "");
	}
	if (rest > 0)
		append_small(text, rest);
	return g_string_free(g_steal_pointer(&text), FALSE);
}

gchar *
axis_books_other_number(const gchar *title)
{
	const gchar *colon = title != NULL ? strstr(title, ": ") : NULL;
	g_autofree gchar *head = colon != NULL ? g_strndup(title, (gsize)(colon - title)) : g_strdup(title);
	guint value = title_number(head);

	if (value == 0)
		return NULL;
	return g_ascii_isdigit(without_article(head)[0]) ? number_words(value) : g_strdup_printf("%u", value);
}

/* part_key() of @text, with a title that is a number as its digits:
 * "Nineteen Thirty-One" is "1931". */
static gchar *
number_key(const gchar *text)
{
	guint value = title_number(text);

	return value > 0 ? g_strdup_printf("%u", value) : part_key(text, -1);
}

/* Whether @word marks a position ("book", "vol", "#", "#2", "no", ...):
 * the words that tell one volume of a title from another, as the release
 * reader takes them (axis-release-book.c). */
static gboolean
position_mark(const gchar *word)
{
	static const gchar *const marks[] = { "book", "bk", "vol", "volume", "part", "no", "number", "#", NULL };

	return g_strv_contains(marks, word) || (word[0] == '#' && g_ascii_isdigit(word[1]));
}

/* Whether @word, which starts with a digit, may stand in a note of the
 * edition: a year alone (1400 to 2199), or an ordinal right before
 * "anniversary" (@next) ("10th Anniversary Edition"). */
static gboolean
edition_number(
	const gchar *word,
	const gchar *next
){
	gsize digits = strspn(word, "0123456789");
	static const gchar *const ordinals[] = { "st", "nd", "rd", "th", NULL };

	if (digits == 4 && word[4] == '\0' && (word[0] == '1' ? word[1] >= '4' : word[0] == '2' && word[1] <= '1'))
		return TRUE;
	return digits > 0 && digits <= 3 && g_strv_contains(ordinals, word + digits) && g_strcmp0(next, "anniversary") == 0;
}

/*
 * Whether the group @inside (the text between a title's trailing brackets)
 * is only a note of the edition: it holds one of the words "bonus",
 * "edition", "unabridged", "abridged", "tie-in", "annotated", "illustrated",
 * "anniversary", "deluxe", "expanded" or "uncut" ("Movie Tie-in Edition"); or
 * it is one word that names a file's form ("html", "retail"); or it
 * starts with "with", "plus", "featuring", "includes" or "including" and
 * holds a word of what comes with a book ("with bonus short story ...",
 * "Includes an Excerpt of ...", not "With Love").  An omnibus or a box set
 * is another book than the one it gathers; and a group with a mark of a
 * position or a number ("Deluxe Edition, Book Two", "Illustrated, Part II",
 * "Deluxe Edition 2") may tell one volume from another: those stay, but for
 * a year ("2019 Edition") and an anniversary ("25th Anniversary Edition").
 */
static gboolean
edition_note(const gchar *inside)
{
	static const gchar *const leads[] = { "with", "plus", "featuring", "includes", "including", NULL };
	static const gchar *const extras[] = { "bonus", "story", "stories", "novella", "novellas", "excerpt", "preview",
		"extra", "extras", "content", "material", "chapter", "chapters", "afterword", "foreword", "introduction",
		"essay", "essays", "interview", NULL };
	static const gchar *const forms[] = { "html", "epub", "mobi", "azw", "azw3", "pdf", "lit", "rtf", "txt", "ebook",
		"kindle", "retail", "ocr", NULL };
	g_auto(GStrv) words = note_words(inside);
	gboolean lead;
	gboolean note = FALSE;
	gboolean extra = FALSE;
	guint i;

	if (words[0] == NULL)
		return FALSE;
	if (words[1] == NULL && g_strv_contains(forms, words[0]))
		return TRUE;
	lead = g_strv_contains(leads, words[0]);
	for (i = 0; words[i] != NULL; i++) {
		const gchar *next = words[i + 1];

		if (strcmp(words[i], "omnibus") == 0 || strcmp(words[i], "boxset") == 0 ||
		    ((strcmp(words[i], "box") == 0 || strcmp(words[i], "boxed") == 0) && g_strcmp0(next, "set") == 0))
			return FALSE;
		if (position_mark(words[i]) || (g_ascii_isdigit(words[i][0]) && !edition_number(words[i], next)))
			return FALSE;
		if (g_strv_contains(edition_words, words[i]) || (strcmp(words[i], "tie") == 0 && g_strcmp0(next, "in") == 0))
			note = TRUE;
		if (g_strv_contains(extras, words[i]))
			extra = TRUE;
	}
	return note || (lead && extra);
}

/* @title without the trailing bracketed groups (up to three) that name a
 * position or a series ("Grey (Saltmere Cycle, Book 3)" is "Grey"), and,
 * with @notes, those that are only a note of the edition ("Grey (Movie
 * Tie-in Edition)" is "Grey").  A group that is neither ("Grey (Director's
 * Cut)", "Grey (Part 2)", "Grey (Omnibus Edition)") stays, and so does a
 * title that would be left empty. */
static gchar *
without_tail(
	const gchar *title,
	gboolean     notes
){
	g_autofree gchar *text = g_strstrip(g_strdup(title));
	guint round;

	for (round = 0; round < 3; round++) {
		gsize n = strlen(text);
		gchar close = n > 0 ? text[n - 1] : '\0';
		gchar open = close == ')' ? '(' : close == ']' ? '[' : '\0';
		gchar *start;
		g_autofree gchar *inside = NULL;
		g_autofree gchar *rest = NULL;

		if (open == '\0')
			break;
		start = strrchr(text, open);
		if (start == NULL)
			break;
		inside = g_strndup(start + 1, (gsize)(text + n - 1 - (start + 1)));
		if (!names_position(inside) && !(notes && edition_note(inside)))
			break;
		rest = g_strstrip(g_strndup(text, (gsize)(start - text)));
		if (rest[0] == '\0')
			break;
		g_free(text);
		text = g_steal_pointer(&rest);
	}
	return g_steal_pointer(&text);
}

/* The series rule alone, for a provider's title and a file's alike. */
static gchar *
without_series_tail(const gchar *title)
{
	return without_tail(title, FALSE);
}

/* @name folded for comparing: hyphens ignored ("Bo Se-ri" is "Bo Seri"). */
gchar *
axis_books_name_words(const gchar *name)
{
	g_autoptr(GString) plain = g_string_new(NULL);
	const gchar *p;

	for (p = name != NULL ? name : ""; *p != '\0'; p = g_utf8_next_char(p)) {
		gunichar c = g_utf8_get_char(p);

		if (c != '-' && c != 0x2010 && c != 0x2011)
			g_string_append_unichar(plain, c);
	}
	return axis_meta_book_words(plain->str);
}

/* Whether @prefix names one of @authors, "Last, First" or "First Last". */
static gboolean
prefix_is_author(
	const gchar *prefix,
	const gchar *authors
){
	g_autofree gchar *prefix_natural = axis_books_author_natural(prefix);
	g_autofree gchar *prefix_words = axis_books_name_words(prefix_natural);
	g_auto(GStrv) segments = NULL;
	guint i;

	if (prefix_words == NULL)
		return FALSE;
	segments = g_strsplit_set(authors, ";&", -1);
	for (i = 0; segments[i] != NULL; i++) {
		g_autofree gchar *segment = trim_name(segments[i]);
		g_autofree gchar *natural = axis_books_author_natural(segment);
		g_autofree gchar *words = axis_books_name_words(natural);
		g_auto(GStrv) pieces = NULL;
		guint k;

		if (words != NULL && strcmp(words, prefix_words) == 0)
			return TRUE;
		/* "Ann Example, Bob Other": names joined by commas. */
		pieces = g_strsplit(segment, ",", -1);
		for (k = 0; strcmp(natural, segment) == 0 && g_strv_length(pieces) > 1 && pieces[k] != NULL; k++) {
			g_autofree gchar *piece = trim_name(pieces[k]);
			g_autofree gchar *piece_words = axis_books_name_words(piece);

			if (piece_words != NULL && strcmp(piece_words, prefix_words) == 0)
				return TRUE;
		}
	}
	return FALSE;
}

/* Whether @text, a subtitle, is only a publisher's label: "A Novel", "A
 * Novella", "A Thriller", "A Memoir", "A Mystery" or "A Romance". */
static gboolean
is_label(const gchar *text)
{
	static const gchar *const labels[] = { "anovel", "anovella", "athriller", "amemoir", "amystery", "aromance",
		NULL };
	g_autofree gchar *raw = axis_release_title_key(text);

	return raw != NULL && g_strv_contains(labels, raw);
}

gchar *
axis_books_without_label(const gchar *title)
{
	const gchar *colon = title != NULL ? strrchr(title, ':') : NULL;

	if (colon == NULL || colon == title || !is_label(colon + 1))
		return g_strdup(title);
	return g_strchomp(g_strndup(title, (gsize)(colon - title)));
}

/* @title (taken) without a last subtitle that is only a publisher's label:
 * "Grey: A Novel" is "Grey", which a provider's search finds where it does
 * not find the whole; and then without the trailing groups that a series
 * left before the label ("Grey (Saltmere Cycle, Book 3): A Novel" is
 * "Grey"). */
static gchar *
without_label(gchar *title)
{
	gchar *colon = strrchr(title, ':');
	gchar *bare;

	if (colon == NULL || colon == title || !is_label(colon + 1))
		return title;
	*colon = '\0';
	g_strchomp(title);
	bare = without_series_tail(title);
	g_free(title);
	return bare;
}

gchar *
axis_books_clean_title(
	const gchar *title,
	const gchar *authors
){
	g_autofree gchar *tail = NULL;
	const gchar *dash;

	if (title == NULL)
		return NULL;
	tail = without_series_tail(title);
	dash = strstr(tail, " - ");
	if (authors != NULL && dash != NULL && dash != tail && dash[3] != '\0') {
		g_autofree gchar *prefix = g_strstrip(g_strndup(tail, (gsize)(dash - tail)));
		g_autofree gchar *rest = g_strstrip(g_strdup(dash + 3));

		if (rest[0] != '\0' && prefix_is_author(prefix, authors))
			return without_label(g_steal_pointer(&rest));
	}
	return without_label(g_steal_pointer(&tail));
}

gchar *
axis_books_bare_title(const gchar *title)
{
	g_autofree gchar *end = NULL;
	const gchar *colon;

	if (title == NULL)
		return NULL;
	end = without_tail(title, TRUE);
	/* "Grey (Deluxe Edition): Ashes" is "Grey: Ashes". */
	colon = strchr(end, ':');
	if (colon != NULL && colon != end) {
		g_autofree gchar *before = g_strstrip(g_strndup(end, (gsize)(colon - end)));
		g_autofree gchar *head = without_tail(before, TRUE);

		if (strcmp(head, before) != 0)
			return g_strconcat(head, colon, NULL);
	}
	return g_steal_pointer(&end);
}

/* A title's keys: the whole, the part before its first colon (the whole
 * when it has none) and the part after it (its subtitle, %NULL for none),
 * each folded without a leading article; with @numbers, the first two as
 * digits when they are a number (number_key()). */
static void
title_parts(
	const gchar  *title,
	gboolean      numbers,
	gchar       **whole,
	gchar       **head,
	gchar       **subtitle
){
	g_autofree gchar *own = title != NULL ? without_series_tail(title) : NULL;
	const gchar *colon = own != NULL ? strchr(own, ':') : NULL;

	*whole = NULL;
	*head = NULL;
	*subtitle = NULL;
	if (own == NULL)
		return;
	title = own;
	*whole = numbers ? number_key(title) : part_key(title, -1);
	if (colon == NULL || colon == title) {
		*head = g_strdup(*whole);
		return;
	}
	/* The part before the colon without the groups of a series at its end
	 * ("Grey (Saltmere Cycle, Book 3): Ashes"). */
	{
		g_autofree gchar *before = g_strndup(title, (gsize)(colon - title));
		g_autofree gchar *bare = without_series_tail(before);

		*head = numbers ? number_key(bare) : part_key(bare, -1);
	}
	*subtitle = part_key(colon + 1, -1);
	/* A publisher's label ("A Novel") is no subtitle. */
	if (*subtitle != NULL && is_label(colon + 1))
		g_clear_pointer(subtitle, g_free);
}

void
axis_books_title_keys_init(
	AxisBooksTitleKeys *keys,
	const gchar        *title
){
	title_parts(title, TRUE, &keys->whole, &keys->head, &keys->subtitle);
}

void
axis_books_title_keys_clear(AxisBooksTitleKeys *keys)
{
	g_clear_pointer(&keys->whole, g_free);
	g_clear_pointer(&keys->head, g_free);
	g_clear_pointer(&keys->subtitle, g_free);
}

gboolean
axis_books_title_keys_fit(
	const AxisBooksTitleKeys *keys,
	const AxisBooksTitleKeys *other
){
	/* The whole titles, folded, alike ("Saga Book One" is "Saga: Book
	 * One"). */
	if (keys->whole != NULL && other->whole != NULL && strcmp(keys->whole, other->whole) == 0)
		return TRUE;
	/* The same title before a subtitle: a subtitle missing on one side, or
	 * the same on both ("Saga (Saltmere Cycle, Book 1): Ashes"), fits; two
	 * different subtitles never do ("Saga: Book One" is not "Saga: Book
	 * Two"). */
	if (keys->head == NULL || other->head == NULL || strcmp(keys->head, other->head) != 0)
		return FALSE;
	return keys->subtitle == NULL || other->subtitle == NULL || strcmp(keys->subtitle, other->subtitle) == 0;
}

/* Whether @title fits the title whose keys are @other. */
static gboolean
fits_keys(
	const gchar              *title,
	const AxisBooksTitleKeys *other
){
	AxisBooksTitleKeys keys;
	gboolean fits;

	axis_books_title_keys_init(&keys, title);
	fits = axis_books_title_keys_fit(&keys, other);
	axis_books_title_keys_clear(&keys);
	return fits;
}

gboolean
axis_books_title_fits(
	const gchar *title,
	const gchar *other
){
	AxisBooksTitleKeys other_keys;
	gboolean fits;

	axis_books_title_keys_init(&other_keys, other);
	fits = fits_keys(title, &other_keys);
	axis_books_title_keys_clear(&other_keys);
	return fits;
}

/* A mark on a letter of the scripts that are written without it too ("Cafe"),
 * and an apostrophe: no matter when two titles are compared. */
static gboolean
small_mark(gunichar c)
{
	return (c >= 0x0300 && c <= 0x036f) || c == '\'' || c == '`' || c == 0x2018 || c == 0x2019 || c == 0x02bc;
}

/* Ends the word @word of whole_words(): as its title key ("II" is "2"), or
 * folded when it has a mark that the key would leave out, which in some
 * scripts is a vowel. */
static void
end_word(
	GString  *out,
	GString  *word,
	gboolean *marked
){
	g_autofree gchar *folded = NULL;

	if (word->len == 0)
		return;
	folded = *marked ? NULL : axis_release_title_key(word->str);
	if (folded == NULL || folded[0] == '\0') {
		g_free(folded);
		folded = g_utf8_casefold(word->str, (gssize)word->len);
	}
	g_string_append_printf(out, "%s%s", out->len > 0 ? " " : "", folded);
	g_string_truncate(word, 0);
	*marked = FALSE;
}

/* @title without a last subtitle that is exactly a publisher's label, word
 * for word ("Grey: A Novel"): stricter than axis_books_without_label(), which
 * the match uses and which takes "A Nove*l" for the label too. */
static gchar *
without_label_words(const gchar *title)
{
	static const gchar *const labels[] = { "a novel", "a novella", "a thriller", "a memoir", "a mystery", "a romance",
		NULL };
	const gchar *colon = strrchr(title, ':');
	g_autofree gchar *words = colon != NULL && colon != title ? axis_meta_book_words(colon + 1) : NULL;

	if (words == NULL || !g_strv_contains(labels, words))
		return g_strdup(title);
	return g_strchomp(g_strndup(title, (gsize)(colon - title)));
}

/* The whole of @title for axis_books_title_same(): each of its words folded,
 * one space between two, without its article and a publisher's label at its
 * end.  What a title key runs together stays apart ("Grey 1-2" is not "Grey
 * 12"), and what it leaves out and may tell two titles apart stays ("C++",
 * "C#").  %NULL for a title without a word. */
static gchar *
whole_words(const gchar *title)
{
	g_autofree gchar *unlabelled = without_label_words(title);
	g_autofree gchar *own = unlabelled != NULL ? without_articles(unlabelled, -1) : NULL;
	g_autofree gchar *plain = own != NULL ? g_utf8_normalize(own, -1, G_NORMALIZE_NFKD) : NULL;
	g_autoptr(GString) out = g_string_new(NULL);
	g_autoptr(GString) word = g_string_new(NULL);
	gboolean marked = FALSE;
	const gchar *p;

	for (p = plain != NULL ? plain : ""; *p != '\0'; p = g_utf8_next_char(p)) {
		gunichar c = g_utf8_get_char(p);

		if (small_mark(c))
			continue;
		if (g_unichar_isalnum(c) || g_unichar_ismark(c)) {
			marked = marked || g_unichar_ismark(c);
			g_string_append_unichar(word, c);
			continue;
		}
		end_word(out, word, &marked);
		switch (g_unichar_type(c)) {
		case G_UNICODE_MATH_SYMBOL:
		case G_UNICODE_CURRENCY_SYMBOL:
		case G_UNICODE_OTHER_SYMBOL:
			g_string_append_unichar(g_string_append_c(out, ' '), c);
			break;
		default:
			if (c == '&')
				g_string_append(out, out->len > 0 ? " and" : "and");
			else if (c == '#' || c == '%' || c == '@')
				g_string_append_printf(out, " %c", (gchar)c);
			break;
		}
	}
	end_word(out, word, &marked);
	return out->len > 0 ? g_string_free(g_steal_pointer(&out), FALSE) : NULL;
}

gboolean
axis_books_title_same(
	const gchar *title,
	const gchar *other
){
	g_autofree gchar *a = title != NULL ? whole_words(title) : NULL;
	g_autofree gchar *b = other != NULL ? whole_words(other) : NULL;

	return a != NULL && b != NULL && strcmp(a, b) == 0 && axis_books_title_fits(title, other);
}

/* Whether @text says only which volume or edition of a title it is ("Book
 * Two", "Part 2", "03", "Volume III", "Deluxe Edition"): no title of its
 * own. */
static gboolean
only_volume(const gchar *text)
{
	static const gchar *const numbers[] = { "one", "two", "three", "four", "five", "six", "seven", "eight", "nine",
		"ten", "eleven", "twelve", "first", "second", "third", "fourth", "fifth", "last", "the", "a", "of", "and",
		NULL };
	g_auto(GStrv) words = note_words(text);
	guint i;

	for (i = 0; words[i] != NULL; i++) {
		if (!position_mark(words[i]) && !g_ascii_isdigit(words[i][0]) && !g_strv_contains(numbers, words[i]) &&
		    !g_strv_contains(edition_words, words[i]) && words[i][strspn(words[i], "ivx")] != '\0')
			return FALSE;
	}
	return TRUE;
}

/* Whether @text says that it gathers several books ("Omnibus", "Box Set",
 * "Collection"). */
static gboolean
gathers(const gchar *text)
{
	static const gchar *const gathered[] = { "omnibus", "boxset", "boxed", "collection", "collected", "complete", NULL };
	g_auto(GStrv) words = note_words(text);
	guint i;

	for (i = 0; words[i] != NULL; i++) {
		if (g_strv_contains(gathered, words[i]) || (strcmp(words[i], "box") == 0 && g_strcmp0(words[i + 1], "set") == 0))
			return TRUE;
	}
	return FALSE;
}

/* What @text holds after the separator at @p (" - " or ":"), trimmed;
 * %NULL when @p is at none, or nothing stands on one side of it. */
static gchar *
after_separator(
	const gchar *text,
	const gchar *p
){
	gsize skip = g_str_has_prefix(p, " - ") ? 3 : *p == ':' ? 1 : 0;
	gchar *rest;

	if (skip == 0 || p == text)
		return NULL;
	rest = g_strstrip(g_strdup(p + skip));
	if (rest[0] == '\0')
		g_clear_pointer(&rest, g_free);
	return rest;
}

gboolean
axis_books_title_ends_with(
	const gchar *title,
	const gchar *other
){
	AxisBooksTitleKeys keys;
	gboolean ends = FALSE;
	const gchar *p;

	if (title == NULL || other == NULL)
		return FALSE;
	/* A title may be nothing but separators, so what decides nearly every one
	 * of them comes first: whether the rest fits, with the keys of @other made
	 * once.  (What gathers several books before one separator does before
	 * every later one too, so the order of the questions changes no answer.) */
	axis_books_title_keys_init(&keys, other);
	for (p = title; *p != '\0' && !ends; p++) {
		g_autofree gchar *rest = after_separator(title, p);
		g_autofree gchar *before = NULL;

		if (rest == NULL || !fits_keys(rest, &keys) || only_volume(rest) || is_label(rest))
			continue;
		before = g_strndup(title, (gsize)(p - title));
		if (gathers(before))
			break;
		ends = TRUE;
	}
	axis_books_title_keys_clear(&keys);
	return ends;
}

gchar *
axis_books_title_after_series(const gchar *title)
{
	const gchar *p;

	if (title == NULL)
		return NULL;
	for (p = title + strlen(title); p-- > title; ) {
		g_autofree gchar *rest = after_separator(title, p);
		g_autofree gchar *before = NULL;

		if (rest == NULL)
			continue;
		/* (The dearest question, is_label(), last: a title may be nothing but
		 * separators.) */
		before = g_strndup(title, (gsize)(p - title));
		if (names_position(before) && !gathers(before) && !only_volume(rest) && !is_label(rest))
			return g_steal_pointer(&rest);
	}
	return NULL;
}

/* Whether @text (words, as axis_meta_book_words() gives them, after a
 * space) starts with the title @title, before a subtitle. */
static gboolean
goes_on_with(
	const gchar *text,
	const gchar *title
){
	g_autofree gchar *head = g_strndup(title, strcspn(title, ":"));
	g_autofree gchar *words = axis_meta_book_words(without_article(head));
	gsize n = words != NULL ? strlen(words) : 0;

	text = without_article(text);
	return n > 0 && strncmp(text, words, n) == 0 && (text[n] == '\0' || text[n] == ' ');
}

/* Whether the work's title @work names another form of the book than the
 * file's title @title does, or a book about it: a comic, a play, a study
 * guide, notes on it or a companion to it.  Words that a novel's title may
 * have too ("Notes on ...") count only when @title follows them. */
static gboolean
other_form(
	const gchar *work,
	const gchar *title
){
	static const gchar *const forms[] = { "graphic novel", "dramatis", "dramatiz", "adaptation", "screenplay",
		"stage play", "playscript", "bbc radio", "full cast", "study guide", "study notes", "revision notes",
		"reading guide", "readers guide", "reader s guide", "teacher s guide", "workbook" };
	static const gchar *const about[] = { "notes on", "notes for", "companion to", "guide to", "summary of",
		"analysis of" };
	g_autofree gchar *a = axis_meta_book_words(work);
	g_autofree gchar *b = axis_meta_book_words(title);
	g_autofree gchar *number = axis_books_other_number(title);
	guint i;

	if (a == NULL)
		return FALSE;
	for (i = 0; i < G_N_ELEMENTS(forms); i++) {
		if (strstr(a, forms[i]) != NULL && (b == NULL || strstr(b, forms[i]) == NULL))
			return TRUE;
	}
	for (i = 0; b != NULL && i < G_N_ELEMENTS(about); i++) {
		const gchar *at = strstr(a, about[i]);

		if (at == NULL || strstr(b, about[i]) != NULL)
			continue;
		at += strlen(about[i]);
		if (goes_on_with(at, title) || (number != NULL && goes_on_with(at, number)))
			return TRUE;
	}
	return FALSE;
}

/* Whether @a becomes @b with at most @edits letters put in, left out or
 * written otherwise. */
static gboolean
within_edits(
	const gunichar *a,
	const gunichar *b,
	guint           edits
){
	while (*a != 0 && *a == *b) {
		a++;
		b++;
	}
	if (*a == 0 && *b == 0)
		return TRUE;
	if (edits == 0)
		return FALSE;
	return (*a != 0 && *b != 0 && within_edits(a + 1, b + 1, edits - 1)) ||
		(*a != 0 && within_edits(a + 1, b, edits - 1)) || (*b != 0 && within_edits(a, b + 1, edits - 1));
}

/* What of @title tells one volume from another, in its order: its digits
 * and roman numerals (as its key @key has them) and its number words. */
static gchar *
number_marks(
	const gchar *title,
	const gchar *key
){
	static const gchar *const ordinals[] = { "first", "second", "third", "fourth", "fifth", "sixth", "seventh", "eighth",
		"ninth", "tenth", "last", NULL };
	g_auto(GStrv) words = note_words(title);
	GString *marks = g_string_new(NULL);
	guint i;

	for (i = 0; key[i] != '\0'; i++) {
		if (g_ascii_isdigit(key[i]))
			g_string_append_c(marks, key[i]);
	}
	for (i = 0; words[i] != NULL; i++) {
		if (small_number(words[i]) > 0 || g_strv_contains(ordinals, words[i]))
			g_string_append_printf(marks, " %s", words[i]);
	}
	return g_string_free(marks, FALSE);
}

gboolean
axis_books_title_slip(
	const gchar *title,
	const gchar *other
){
	g_autofree gchar *whole = NULL;
	g_autofree gchar *head = NULL;
	g_autofree gchar *subtitle = NULL;
	g_autofree gchar *other_whole = NULL;
	g_autofree gchar *other_head = NULL;
	g_autofree gchar *other_subtitle = NULL;
	guint i;

	title_parts(title, FALSE, &whole, &head, &subtitle);
	title_parts(other, FALSE, &other_whole, &other_head, &other_subtitle);
	if (whole == NULL || head == NULL || other_whole == NULL || other_head == NULL ||
	    axis_books_title_fits(title, other))
		return FALSE;
	/* The whole titles, or the same titles before a subtitle that one of
	 * them lacks. */
	for (i = 0; i < 2; i++) {
		const gchar *a = i == 0 ? whole : head;
		const gchar *b = i == 0 ? other_whole : other_head;
		g_autofree gchar *marks = number_marks(title, a);
		g_autofree gchar *other_marks = number_marks(other, b);
		g_autofree gunichar *letters = NULL;
		g_autofree gunichar *other_letters = NULL;
		glong n = 0;
		glong other_n = 0;

		if (i == 1 && subtitle != NULL && other_subtitle != NULL)
			continue;
		letters = g_utf8_to_ucs4_fast(a, -1, &n);
		other_letters = g_utf8_to_ucs4_fast(b, -1, &other_n);
		if (n >= 8 && other_n >= 8 && strcmp(marks, other_marks) == 0 && within_edits(letters, other_letters, 2))
			return TRUE;
	}
	return FALSE;
}

/* The two halves of @title at the first place at or after *@at where it
 * names two books ("Grey and the Lantern", "Grey & Lantern Hours", "Grey /
 * Lantern Hours"), with *@at moved past it; %FALSE when there is none. */
static gboolean
halves(
	const gchar  *title,
	gsize        *at,
	gchar       **first,
	gchar       **second
){
	static const gchar *const between[] = { " and ", " & ", " + ", "/" };
	gsize i;
	guint k;

	for (i = *at; title[i] != '\0'; i++) {
		for (k = 0; k < G_N_ELEMENTS(between); k++) {
			gsize n = strlen(between[k]);

			if (i == 0 || g_ascii_strncasecmp(title + i, between[k], n) != 0)
				continue;
			*first = g_strstrip(g_strndup(title, i));
			*second = g_strstrip(g_strdup(title + i + n));
			*at = i + 1;
			if ((*first)[0] != '\0' && (*second)[0] != '\0')
				return TRUE;
			g_clear_pointer(first, g_free);
			g_clear_pointer(second, g_free);
		}
	}
	return FALSE;
}

/* The second half of @title, which names two books, when its first half is
 * the title @first; %NULL otherwise. */
static gchar *
half_after(
	const gchar *title,
	const gchar *first
){
	gsize at = 0;
	gchar *a = NULL;
	gchar *b = NULL;

	while (halves(title, &at, &a, &b)) {
		g_autofree gchar *half = a;

		if (axis_books_title_fits(half, first))
			return b;
		g_free(b);
	}
	return NULL;
}

/* A place where a title names two books: the keys of its first half, and its
 * second half with its keys, which are made when they are first asked for
 * (@read). */
typedef struct
{
	AxisBooksTitleKeys  first;
	gchar              *second;
	AxisBooksTitleKeys  keys;
	gboolean            read;
} Halves;

static void
halves_clear(gpointer data)
{
	Halves *place = data;

	axis_books_title_keys_clear(&place->first);
	g_clear_pointer(&place->second, g_free);
	axis_books_title_keys_clear(&place->keys);
}

/* The keys of the second half of @place. */
static const AxisBooksTitleKeys *
second_keys(Halves *place)
{
	if (!place->read)
		axis_books_title_keys_init(&place->keys, place->second);
	place->read = TRUE;
	return &place->keys;
}

/* Every place where @title names two books, in their order (of Halves). */
static GArray *
all_halves(const gchar *title)
{
	GArray *places = g_array_new(FALSE, TRUE, sizeof(Halves));
	gsize at = 0;
	gchar *first = NULL;
	gchar *second = NULL;

	g_array_set_clear_func(places, halves_clear);
	while (halves(title, &at, &first, &second)) {
		Halves place = { 0 };

		axis_books_title_keys_init(&place.first, first);
		g_free(first);
		place.second = second;
		g_array_append_val(places, place);
	}
	return places;
}

gboolean
axis_books_title_pair(
	const gchar *title,
	const gchar *other
){
	g_autoptr(GArray) places = NULL;
	g_autoptr(GArray) theirs = NULL;
	guint i;
	guint j;

	if (title == NULL || other == NULL || strlen(title) > PAIR_MAX || strlen(other) > PAIR_MAX)
		return FALSE;
	/* Each place of the one is tried with each of the other, up to the first
	 * whose first half fits.  A title may be nothing but "/", so each half is
	 * read once, and only the keys are compared for every two places: read
	 * anew for each two, a title of 150 bytes took a third of a second. */
	places = all_halves(title);
	theirs = places->len > 0 ? all_halves(other) : NULL;
	for (i = 0; theirs != NULL && i < places->len; i++) {
		Halves *place = &g_array_index(places, Halves, i);

		for (j = 0; j < theirs->len; j++) {
			Halves *their = &g_array_index(theirs, Halves, j);

			if (!axis_books_title_keys_fit(&place->first, &their->first))
				continue;
			if (axis_books_title_keys_fit(second_keys(place), second_keys(their)))
				return TRUE;
			break;
		}
	}
	return FALSE;
}

/* other_form() of a work's title @work with its subtitle (nullable). */
static gboolean
work_other_form(
	const gchar *work,
	const gchar *subtitle,
	const gchar *title
){
	g_autofree gchar *whole = g_strdup_printf("%s: %s", work, subtitle != NULL ? subtitle : "");

	return other_form(whole, title);
}

/* Whether @word is an initial ("K.", "K") or a suffix of a name. */
static gboolean
short_word(const gchar *word)
{
	gsize n = strlen(word);

	return n == 1 || (n == 2 && word[1] == '.');
}

gchar *
axis_books_author_natural(const gchar *name)
{
	static const gchar *const suffixes[] = { "jr", "jr.", "sr", "sr.", "ii", "iii", "iv", NULL };
	g_auto(GStrv) parts = NULL;
	g_auto(GStrv) before = NULL;
	g_auto(GStrv) after = NULL;
	g_autofree gchar *last = NULL;
	g_autofree gchar *given = NULL;
	g_autofree gchar *lower = NULL;
	guint n_before;
	guint n_after;
	guint full = 0;
	guint i;

	if (name == NULL)
		return NULL;
	parts = g_strsplit(name, ",", -1);
	if (g_strv_length(parts) != 2)
		return g_strdup(name);
	last = g_strstrip(g_strdup(parts[0]));
	given = g_strstrip(g_strdup(parts[1]));
	if (last[0] == '\0' || given[0] == '\0')
		return g_strdup(name);
	lower = g_ascii_strdown(given, -1);
	if (g_strv_contains(suffixes, lower))
		return g_strdup(name);
	before = g_strsplit_set(last, " \t", -1);
	after = g_strsplit_set(given, " \t", -1);
	n_before = 0;
	for (i = 0; before[i] != NULL; i++)
		n_before += before[i][0] != '\0';
	n_after = 0;
	for (i = 0; after[i] != NULL; i++) {
		if (after[i][0] == '\0')
			continue;
		n_after++;
		if (!short_word(after[i]))
			full++;
	}
	/* "Stephenson, Neal", "Le Guin, Ursula K.", "Tolkien, J. R. R.": a
	 * family name of one or two words, and given names of which one at most
	 * is written in full.  "Neal Stephenson, Neil Gaiman" is two people. */
	if (n_before == 0 || n_before > 2 || n_after == 0 || n_after > 3 || full > 1)
		return g_strdup(name);
	return g_strdup_printf("%s %s", given, last);
}

gboolean
axis_books_no_author(const gchar *authors)
{
	static const gchar *const none[] = { "unknown", "unknown author", "various", "various authors", "author", "n a",
		"none", NULL };
	g_autofree gchar *words = authors != NULL ? axis_meta_book_words(authors) : NULL;

	return words == NULL || words[0] == '\0' || g_strv_contains(none, words);
}

/* The file's own name, without its folders and its ending; %NULL for none. */
static gchar *
name_of(const gchar *path)
{
	const gchar *base = path != NULL ? strrchr(path, '/') : NULL;
	gchar *name;
	gchar *dot;

	base = base != NULL ? base + 1 : path;
	if (base == NULL || base[0] == '\0')
		return NULL;
	name = axis_library_name_display(base);
	dot = name != NULL ? strrchr(name, '.') : NULL;
	if (dot != NULL && dot != name && strlen(dot) <= 6 && strchr(dot, ' ') == NULL)
		*dot = '\0';
	return name;
}

/* Whether the words @words (axis_meta_book_words()) hold @piece, one word or
 * several, as whole words. */
static gboolean
has_words(
	const gchar *words,
	const gchar *piece
){
	gsize n = strlen(piece);
	const gchar *at;

	for (at = words != NULL ? strstr(words, piece) : NULL; at != NULL; at = strstr(at + 1, piece)) {
		if ((at == words || at[-1] == ' ') && (at[n] == '\0' || at[n] == ' '))
			return TRUE;
	}
	return FALSE;
}

gboolean
axis_books_name_tells_other(
	const gchar *path,
	const gchar *dir_title
){
	/* What comes with a book as a file of its own: what the study-guide
	 * rule knows (other_form()), and the plain cases of the attack on the
	 * import folder (part A, finding 1b). */
	static const gchar *const pieces[] = { "map", "maps", "errata", "erratum", "corrections", "guide", "guides",
		"study guide", "study notes", "revision notes", "reading guide", "readers guide", "reader s guide",
		"teacher s guide", "teachers guide", "workbook", "exercises", "questions", "discussion", "answers",
		"answer key", "interview", "companion", "notes", "glossary", "appendix", "supplement", "extras", "bonus",
		"sample", "excerpt", "extract", "preview", "cover", "poster", "artwork", "illustrations", "timeline",
		"family tree", "graphic novel", "screenplay", "summary", "analysis" };
	g_autofree gchar *name = name_of(path);
	g_autofree gchar *words = name != NULL ? axis_meta_book_words(name) : NULL;
	g_autofree gchar *dir_words = dir_title != NULL ? axis_meta_book_words(dir_title) : NULL;
	guint i;

	for (i = 0; words != NULL && i < G_N_ELEMENTS(pieces); i++) {
		if (has_words(words, pieces[i]) && !has_words(dir_words, pieces[i]))
			return TRUE;
	}
	return FALSE;
}

/* @text without a number that starts it ("008 Grey" is "Grey"). */
static const gchar *
without_number(const gchar *text)
{
	const gchar *p = text + strspn(text, "0123456789");

	if (p == text || (*p != ' ' && *p != '.'))
		return text;
	p += strspn(p, " .");
	return *p != '\0' ? p : text;
}

gchar *
axis_books_name_author(
	const gchar *path,
	const gchar *title
){
	g_autofree gchar *name = name_of(path);
	g_autofree gchar *author = NULL;
	g_auto(GStrv) parts = NULL;
	gboolean titled = FALSE;
	guint i;

	if (name == NULL || title == NULL)
		return NULL;
	parts = g_strsplit(name, " - ", -1);
	for (i = 0; parts[i] != NULL; i++) {
		const gchar *part = g_strstrip(parts[i]);

		/* A place in a list or a year, and a series in brackets. */
		if (part[strspn(part, "0123456789. ")] == '\0' || (part[0] == '[' && g_str_has_suffix(part, "]")))
			continue;
		if (!titled && (axis_books_title_fits(title, part) || axis_books_title_fits(title, without_number(part)))) {
			titled = TRUE;
			continue;
		}
		/* Two parts that are not the title: neither is told from the
		 * other. */
		if (author != NULL)
			return NULL;
		author = g_strdup(part);
	}
	if (!titled || author == NULL || strpbrk(author, "0123456789") != NULL)
		return NULL;
	return g_steal_pointer(&author);
}

/* Whether the file's own name says what the file does: it holds the title
 * @title (one of four letters or more) and the family name of @author. */
static gboolean
name_agrees(
	const gchar *path,
	const gchar *title,
	const gchar *author
){
	g_autoptr(GPtrArray) families = g_ptr_array_new_with_free_func(g_free);
	g_autofree gchar *name = name_of(path);
	g_autofree gchar *name_key = name != NULL ? axis_release_title_key(name) : NULL;
	g_autofree gchar *title_key = title != NULL ? part_key(title, -1) : NULL;

	if (name_key == NULL || title_key == NULL || strlen(title_key) < 4 || strstr(name_key, title_key) == NULL)
		return FALSE;
	axis_books_add_family(families, author);
	return families->len > 0 && axis_books_names_family(families, name);
}

gchar *
axis_books_swapped_author(const gchar *title)
{
	g_autofree gchar *name = NULL;
	gchar *natural;
	const gchar *start;
	guint words = 0;
	const gchar *p;

	if (title == NULL)
		return NULL;
	/* "2004 - Ann Example": a year or a number before the name. */
	start = title + strspn(title, "0123456789");
	start = start != title && g_str_has_prefix(start, " - ") ? start + 3 : title;
	name = trim_name(start);
	/* A person's name: two to five words, and no digit or colon. */
	if (strpbrk(name, "0123456789:") != NULL)
		return NULL;
	for (p = name; *p != '\0'; p++)
		words += *p != ' ' && (p == name || p[-1] == ' ');
	if (words < 2 || words > 5)
		return NULL;
	natural = axis_books_author_natural(name);
	return natural;
}

/* @author as a provider is asked for it: initials written together, "J. R.
 * R. Placeholder" as "J.R.R. Placeholder", which a provider's search finds
 * where it does not find the first. */
gchar *
axis_books_query_author(const gchar *author)
{
	g_autoptr(GString) text = g_string_new(NULL);
	const gchar *p;

	for (p = author != NULL ? author : ""; *p != '\0'; p++) {
		if (*p == ' ' && p - author >= 2 && p[-1] == '.' && g_ascii_isalpha(p[-2]) &&
		    (p - author == 2 || p[-3] == ' ' || p[-3] == '.') && g_ascii_isalpha(p[1]) && p[2] == '.')
			continue;
		g_string_append_c(text, *p);
	}
	return g_string_free(g_steal_pointer(&text), FALSE);
}

/* Whether the family name of @author is a word of @authors. */
static gboolean
author_fits(
	const gchar *authors,
	const gchar *author
){
	g_autoptr(GPtrArray) families = g_ptr_array_new_with_free_func(g_free);

	axis_books_add_family(families, author);
	return families->len > 0 && axis_books_names_family(families, authors);
}

/* Adds the work @title_id to @works, once. */
static void
add_work(
	GArray *works,
	gint64  title_id
){
	guint k;

	for (k = 0; k < works->len; k++) {
		if (g_array_index(works, gint64, k) == title_id)
			return;
	}
	g_array_append_val(works, title_id);
}

/* The works the answer holds that fit @title and @author: a title key of
 * the work is one of @title's, and a family name of its authors is a word
 * of @author. */
static gboolean
fitting(
	AxisDbConn                 *conn,
	const AxisMetaSearchAnswer *answer,
	const gchar                *title,
	const gchar                *author,
	GArray                     *fit,
	GError                    **error
){
	guint i;

	for (i = 0; answer->titles != NULL && i < answer->titles->len; i++) {
		const AxisMetaTitle *t = g_ptr_array_index(answer->titles, i);
		g_autoptr(GPtrArray) families = g_ptr_array_new_with_free_func(g_free);

		if (t->kind != AXIS_META_KIND_BOOK || t->title == NULL || !axis_books_title_fits(title, t->title))
			continue;
		if (!work_families(conn, t->id, t, families, error))
			return FALSE;
		if (families->len > 0 && axis_books_names_family(families, author))
			add_work(fit, t->id);
	}
	return TRUE;
}

/* Whether @author is an author of the stored work @title_id, not only a
 * contributor: by the whole name, or without @whole_name by the family name. */
static gboolean
written_by(
	AxisDbConn   *conn,
	gint64        title_id,
	const gchar  *author,
	gboolean      whole_name,
	gboolean     *by,
	GError      **error
){
	g_autoptr(GPtrArray) families = g_ptr_array_new_with_free_func(g_free);
	g_autoptr(AxisDbResult) credits = NULL;
	g_autofree gchar *id = int_text(title_id);
	g_autofree gchar *author_words = axis_books_name_words(author);
	const gchar *params[1];
	guint k;

	*by = FALSE;
	params[0] = id;
	if (!axis_db_conn_exec(conn, "SELECT a.name FROM meta_book_credit c JOIN meta_book_author a"
	        " ON a.id = c.author_id WHERE c.title_id = $1::bigint AND c.role = 'author' ORDER BY c.position"
	        " LIMIT 20", 1, params, &credits, error))
		return FALSE;
	for (k = 0; k < axis_db_result_get_n_rows(credits); k++) {
		const gchar *name = axis_db_result_get_text(credits, k, 0);
		g_autofree gchar *words = axis_books_name_words(name);

		axis_books_add_family(families, name);
		*by = *by || (words != NULL && g_strcmp0(words, author_words) == 0);
	}
	if (!*by && !whole_name)
		*by = axis_books_names_family(families, author);
	return TRUE;
}

/* The works of @answer that come close to @title by exactly @author, added
 * to @near: one whose title differs by a slip of the pen, and one that names
 * the same two books. */
static gboolean
coming_close(
	AxisDbConn                 *conn,
	const AxisMetaSearchAnswer *answer,
	const gchar                *title,
	const gchar                *author,
	GArray                     *near,
	GError                    **error
){
	guint i;

	for (i = 0; answer->titles != NULL && i < answer->titles->len; i++) {
		const AxisMetaTitle *t = g_ptr_array_index(answer->titles, i);
		gboolean by = FALSE;

		if (t->kind != AXIS_META_KIND_BOOK || t->title == NULL || axis_books_title_fits(title, t->title) ||
		    (!axis_books_title_slip(title, t->title) && !axis_books_title_pair(title, t->title)))
			continue;
		if (!written_by(conn, t->id, author, TRUE, &by, error))
			return FALSE;
		if (by)
			add_work(near, t->id);
	}
	return TRUE;
}

/*
 * The one of @fit that is the file's beyond doubt, in *@chosen (0 for
 * none): its whole title is @title (or @title without a note of its
 * edition), and @author is one of its authors, not only a contributor (by
 * the family name; with @whole_name, by the whole name).  A provider often
 * lists a work twice, and lists beside it its volumes, its plays and its
 * comics, whose titles say more.  Of several such works, when @provider
 * gives the most read first (AxisMetaProviderInfo.most_read_first), it is
 * the one Axis manages, else the first; otherwise none is (they may be two
 * books, and a person chooses).
 * A comic, a play or a guide of the book, which the file does not say it is,
 * never is; *@only_other: the only work of @fit is one.
 */
static gboolean
settle(
	AxisDbConn                 *conn,
	const AxisMetaProviderInfo *provider,
	const gchar                *title,
	const gchar                *author,
	gboolean                    whole_name,
	const GArray               *fit,
	gint64                     *chosen,
	gboolean                   *only_other,
	GError                    **error
){
	g_autofree gchar *bare = axis_books_bare_title(title);
	g_autofree gchar *whole = title != NULL ? number_key(title) : NULL;
	g_autofree gchar *whole_bare = bare != NULL ? number_key(bare) : NULL;
	gboolean managed = FALSE;
	guint exact = 0;
	guint i;

	*chosen = 0;
	*only_other = FALSE;
	for (i = 0; i < fit->len && !managed; i++) {
		g_autoptr(AxisDbResult) work = NULL;
		gint64 id = g_array_index(fit, gint64, i);
		g_autofree gchar *id_text = int_text(id);
		g_autofree gchar *cleaned = NULL;
		g_autofree gchar *key = NULL;
		const gchar *params[1];
		const gchar *subtitle;
		gboolean partial = FALSE;
		gboolean by = FALSE;
		gboolean has = FALSE;

		params[0] = id_text;
		if (!axis_db_conn_exec(conn, "SELECT t.title, t.subtitle, t.partial_book, EXISTS (SELECT 1 FROM book b"
		        " WHERE b.title_id = t.id) FROM meta_title t WHERE t.id = $1::bigint", 1, params, &work, error))
			return FALSE;
		if (axis_db_result_get_n_rows(work) != 1)
			continue;
		if (title != NULL && work_other_form(axis_db_result_get_text(work, 0, 0), axis_db_result_get_text(work, 0, 1),
		        title)) {
			*only_other = fit->len == 1;
			continue;
		}
		cleaned = axis_books_clean_title(axis_db_result_get_text(work, 0, 0), NULL);
		key = cleaned != NULL ? number_key(cleaned) : NULL;
		if (key == NULL || (g_strcmp0(key, whole) != 0 && g_strcmp0(key, whole_bare) != 0))
			continue;
		axis_db_result_get_boolean(work, 0, 2, &partial);
		axis_db_result_get_boolean(work, 0, 3, &has);
		subtitle = axis_db_result_get_text(work, 0, 1);
		/* (A subtitle that only notes the edition, "30th Anniversary
		 * Edition", tells no volume.) */
		if (partial || (subtitle != NULL && subtitle[0] != '\0' && only_volume(subtitle) && !edition_note(subtitle)))
			continue;
		if (!written_by(conn, id, author, whole_name, &by, error))
			return FALSE;
		if (!by)
			continue;
		exact++;
		if (*chosen == 0 || has)
			*chosen = id;
		managed = has && provider != NULL && provider->most_read_first;
	}
	if (exact > 1 && (provider == NULL || !provider->most_read_first))
		*chosen = 0;
	return TRUE;
}

/* Notes, in @problem (nullable), what was wrong with the provider's answer
 * that the file waits for (@text, taken), as said after "<provider>'s
 * answer about this file ": the first one noted stays. */
static void
note_problem(
	gchar **problem,
	gchar  *text
){
	if (problem != NULL && *problem == NULL)
		*problem = text;
	else
		g_free(text);
}

/* "left out 2 books it could not read: <why>", of @answer (@noun: "book",
 * "edition"). */
static gchar *
left_out_text(
	const AxisMetaSearchAnswer *answer,
	const gchar                *noun
){
	g_autofree gchar *count = answer->left_out > 0 ? g_strdup_printf("%u %s%s", answer->left_out, noun,
		answer->left_out == 1 ? "" : "s") : g_strdup_printf("%ss", noun);

	return answer->left_out_why != NULL ? g_strdup_printf("left out %s it could not read: %s", count,
		answer->left_out_why) : g_strdup_printf("left out %s it could not read", count);
}

/* A search of @title and @author at @provider (of the words @words when they
 * are given): the works that fit, added to @fit, and those that come close,
 * to @near (nullable).  *@answered: the provider answered (in time); *@partly (nullable):
 * its answer was read with books left out, and none of it fits, so that
 * "no book fits" cannot be told from it.  @problem: as note_problem(). */
static gboolean
search(
	AxisBooks                  *self,
	AxisDbConn                 *conn,
	const AxisMetaProviderInfo *provider,
	const gchar                *words,
	const gchar                *title,
	const gchar                *author,
	GArray                     *fit,
	GArray                     *near,
	gboolean                   *answered,
	gboolean                   *partly,
	gchar                     **problem,
	GError                    **error
){
	g_autofree gchar *asked = axis_books_query_author(author);
	g_autofree gchar *text = words != NULL ? g_strdup(words) : g_strdup_printf("%s %s", title, asked);
	g_autoptr(GError) local = NULL;
	AxisMetaSearchAnswer answer;
	guint before = fit->len;
	gboolean ok;

	if (partly != NULL)
		*partly = FALSE;
	memset(&answer, 0, sizeof(answer));
	if (!axis_meta_search(self->meta, provider->name, AXIS_META_KIND_BOOK, text, 0, AXIS_BOOKS_META_WAIT_MS,
	        &answer, &local)) {
		/* Nothing to look for (a title of punctuation): no work. */
		if (g_error_matches(local, AXIS_META_ERROR, AXIS_META_ERROR_INVALID)) {
			*answered = TRUE;
			return TRUE;
		}
		g_propagate_error(error, g_steal_pointer(&local));
		return FALSE;
	}
	*answered = !(answer.saved && answer.fetched_us == 0);
	if (!*answered && answer.unreadable != NULL)
		note_problem(problem, g_strdup_printf("could not be read: %s", answer.unreadable));
	ok = !*answered || (fitting(conn, &answer, title, author, fit, error) &&
		(near == NULL || coming_close(conn, &answer, title, author, near, error)));
	if (ok && *answered && answer.partly && fit->len == before) {
		if (partly != NULL)
			*partly = TRUE;
		note_problem(problem, left_out_text(&answer, "book"));
	}
	axis_meta_search_answer_clear(&answer);
	return ok;
}

/* The works that fit the file's title @cleaned (axis_books_clean_title())
 * and @author: first its title as it writes it; when no work fits, its
 * title without a note of its edition (axis_books_bare_title()), asked for
 * again.  A provider's title is never cut.  An answer read with books left
 * out, of which nothing fits, is no answer (*@answered %FALSE): a book left
 * out may be the file's. */
static gboolean
search_file(
	AxisBooks                  *self,
	AxisDbConn                 *conn,
	const AxisMetaProviderInfo *provider,
	const gchar                *cleaned,
	const gchar                *author,
	GArray                     *fit,
	GArray                     *near,
	gboolean                   *answered,
	gchar                     **problem,
	GError                    **error
){
	g_autofree gchar *bare = axis_books_bare_title(cleaned);
	gboolean partly = FALSE;
	gboolean again = FALSE;
	guint before = fit->len;

	if (!search(self, conn, provider, NULL, cleaned, author, fit, near, answered, &partly, problem, error))
		return FALSE;
	if (!*answered)
		return TRUE;
	if (fit->len == before && bare != NULL && strcmp(bare, cleaned) != 0) {
		if (!search(self, conn, provider, NULL, bare, author, fit, near, answered, &again, problem, error))
			return FALSE;
		if (!*answered)
			return TRUE;
	}
	if (fit->len == before && (partly || again))
		*answered = FALSE;
	return TRUE;
}

/* A search made only for a file that its own words did not find, as search();
 * no more than MORE_LOOKUPS of them for one file (*@more counts them).  An
 * answer that cannot be read finds nothing; *@answered %FALSE: the provider
 * did not answer. */
static gboolean
search_more(
	AxisBooks                  *self,
	AxisDbConn                 *conn,
	const AxisMetaProviderInfo *provider,
	const gchar                *words,
	const gchar                *title,
	const gchar                *author,
	GArray                     *fit,
	GArray                     *near,
	guint                      *more,
	gboolean                   *answered,
	GError                    **error
){
	g_autofree gchar *unread = NULL;

	*answered = TRUE;
	if (*more >= MORE_LOOKUPS)
		return TRUE;
	(*more)++;
	if (!search(self, conn, provider, words, title, author, fit, near, answered, NULL, &unread, error))
		return FALSE;
	*answered = *answered || unread != NULL;
	return TRUE;
}

/* Whether the work @title_id (with @extra, nullable: the answer's work),
 * which an identifier the file gives names, is the one the file says it is:
 * its title fits the file's own title, or what one of the two holds after
 * its series ("Saltmere 7 - Grey", "Saltmere: Grey") fits the other; and,
 * when both name authors, a family name of the work's is a word of the
 * file's, or of the file's own name (an author misspelt inside the file).
 * A comic, a play or a guide of the book that the file says it is is another
 * work (*@other).  A file that gives no title of its own has nothing to say
 * against it. */
static gboolean
work_fits_file(
	AxisDbConn           *conn,
	gint64                title_id,
	const AxisMetaTitle  *extra,
	const AxisBooksSaid  *said,
	gboolean             *fits,
	gboolean             *other,
	GError              **error
){
	g_autoptr(GPtrArray) families = g_ptr_array_new_with_free_func(g_free);
	g_autoptr(AxisDbResult) stored = NULL;
	g_autofree gchar *title_text = int_text(title_id);
	g_autofree gchar *cleaned = axis_books_clean_title(said->title, said->authors);
	g_autofree gchar *bare = axis_books_bare_title(cleaned);
	const gchar *title = extra != NULL ? extra->title : NULL;
	const gchar *subtitle = extra != NULL && extra->book != NULL ? extra->book->subtitle : NULL;
	const gchar *params[1];

	*fits = TRUE;
	*other = FALSE;
	if (said->title == NULL)
		return TRUE;
	if (title == NULL) {
		params[0] = title_text;
		if (!axis_db_conn_exec(conn, "SELECT title, subtitle FROM meta_title WHERE id = $1::bigint", 1, params, &stored,
		        error))
			return FALSE;
		title = axis_db_result_get_n_rows(stored) == 1 ? axis_db_result_get_text(stored, 0, 0) : NULL;
		subtitle = title != NULL ? axis_db_result_get_text(stored, 0, 1) : NULL;
	}
	*other = title != NULL && work_other_form(title, subtitle, said->title);
	/* The file's title as it writes it, else without a note of its
	 * edition; the work's own title is never cut. */
	if (title == NULL || *other || (!axis_books_title_fits(cleaned, title) && !axis_books_title_fits(bare, title) &&
	        !axis_books_title_ends_with(bare, title) && !axis_books_title_ends_with(title, bare))) {
		*fits = FALSE;
		return TRUE;
	}
	if (said->authors == NULL)
		return TRUE;
	if (!work_families(conn, title_id, extra, families, error))
		return FALSE;
	*fits = families->len == 0 || axis_books_names_family(families, said->authors);
	if (!*fits) {
		g_autofree gchar *name = name_of(said->path);

		*fits = name != NULL && axis_books_names_family(families, name);
	}
	return TRUE;
}

/* The work of the file's ISBN: the store's, else the provider's (without a
 * provider: the store's only), and whether it is the one the file says it
 * is, or another form of it (work_fits_file()). */
static gboolean
by_isbn(
	AxisBooks                  *self,
	AxisDbConn                 *conn,
	const AxisMetaProviderInfo *provider,
	const AxisBooksSaid        *said,
	gint64                     *title_id,
	gboolean                   *fits,
	gboolean                   *other,
	gboolean                   *answered,
	gchar                     **problem,
	GError                    **error
){
	g_autoptr(GError) local = NULL;
	const AxisMetaTitle *found = NULL;
	AxisMetaSearchAnswer answer;
	gboolean ok;
	guint i;
	guint n = 0;

	*title_id = 0;
	*fits = FALSE;
	*other = FALSE;
	*answered = TRUE;
	if (!axis_meta_find_book_by_isbn(self->meta, said->isbn, title_id, error))
		return FALSE;
	if (*title_id > 0)
		return work_fits_file(conn, *title_id, NULL, said, fits, other, error);
	if (provider == NULL)
		return TRUE;
	memset(&answer, 0, sizeof(answer));
	if (!axis_meta_find(self->meta, provider->name, AXIS_META_KIND_BOOK, AXIS_META_ISBN_SCHEME, said->isbn,
	        AXIS_BOOKS_META_WAIT_MS, &answer, &local)) {
		if (g_error_matches(local, AXIS_META_ERROR, AXIS_META_ERROR_INVALID))
			return TRUE;
		g_propagate_error(error, g_steal_pointer(&local));
		return FALSE;
	}
	*answered = !(answer.saved && answer.fetched_us == 0);
	if (!*answered && answer.unreadable != NULL)
		note_problem(problem, g_strdup_printf("could not be read: %s", answer.unreadable));
	for (i = 0; answer.titles != NULL && i < answer.titles->len; i++) {
		const AxisMetaTitle *t = g_ptr_array_index(answer.titles, i);

		if (t->kind == AXIS_META_KIND_BOOK) {
			found = t;
			n++;
		}
	}
	/* No work, from an answer that left an edition out: no answer. */
	if (*answered && n == 0 && answer.partly) {
		*answered = FALSE;
		note_problem(problem, left_out_text(&answer, "edition"));
	}
	/* An edition of one work settles it, when it is the file's. */
	ok = TRUE;
	if (n == 1) {
		*title_id = found->id;
		ok = work_fits_file(conn, *title_id, found, said, fits, other, error);
	}
	axis_meta_search_answer_clear(&answer);
	return ok;
}

/* The work the store knows by one of @said's other identifiers ("amazon",
 * "asin" and "mobi-asin": an edition's ASIN; a provider's name: its key of
 * an edition or of the work), when they all name one work and it is the
 * file's.  Never asks a provider. */
static gboolean
by_identifier(
	AxisDbConn           *conn,
	const AxisBooksSaid  *said,
	gint64               *title_id,
	GError              **error
){
	g_autoptr(AxisDbResult) rows = NULL;
	g_autoptr(GString) schemes = g_string_new("{");
	g_autoptr(GString) values = g_string_new("{");
	const gchar *params[2];
	gboolean fits = FALSE;
	gboolean other = FALSE;
	guint i;

	*title_id = 0;
	for (i = 0; said->identifiers != NULL && i + 1 < said->identifiers->len && i < 40; i += 2) {
		const gchar *scheme = g_ptr_array_index(said->identifiers, i);
		const gchar *value = g_ptr_array_index(said->identifiers, i + 1);
		const gchar *p;

		/* (Letters and digits only, as the store keeps them: nothing to
		 * quote in the arrays.) */
		for (p = scheme; *p != '\0' && (g_ascii_isalnum(*p) || *p == '-'); p++)
			;
		if (*p != '\0' || scheme[0] == '\0' || strlen(scheme) > 16)
			continue;
		for (p = value; *p != '\0' && g_ascii_isalnum(*p); p++)
			;
		if (*p != '\0' || value[0] == '\0' || strlen(value) > 24)
			continue;
		g_string_append_printf(schemes, "%s%s", schemes->len > 1 ? "," : "", scheme);
		g_string_append_printf(values, "%s%s", values->len > 1 ? "," : "", value);
	}
	if (schemes->len == 1)
		return TRUE;
	g_string_append_c(schemes, '}');
	g_string_append_c(values, '}');
	params[0] = schemes->str;
	params[1] = values->str;
	if (!axis_db_conn_exec(conn, "WITH said AS (SELECT lower(s) AS scheme, v AS value FROM unnest($1::text[], $2::text[])"
	        " AS x (s, v))"
	        " SELECT DISTINCT w FROM ("
	        "  SELECT e.title_id AS w FROM meta_book_edition e JOIN said ON said.scheme IN ('amazon', 'asin', 'mobi-asin')"
	        "   AND e.asin = upper(said.value)"
	        "  UNION SELECT e.title_id FROM meta_book_edition_key k JOIN meta_book_edition e ON e.id = k.edition_id"
	        "   JOIN said ON k.scheme = said.scheme AND k.value = said.value"
	        "  UNION SELECT t.id FROM meta_title t JOIN said ON t.kind = 'book' AND t.provider = said.scheme"
	        "   AND t.provider_id = said.value) x LIMIT 2", 2, params, &rows, error))
		return FALSE;
	if (axis_db_result_get_n_rows(rows) != 1 || !axis_db_result_get_int64(rows, 0, 0, title_id))
		return TRUE;
	if (!work_fits_file(conn, *title_id, NULL, said, &fits, &other, error))
		return FALSE;
	if (!fits)
		*title_id = 0;
	return TRUE;
}

/* @text without the place in a list that starts it: "23. Grey", "008 Grey",
 * "03 - Ann Example - Grey". */
static const gchar *
without_place(const gchar *text)
{
	gsize n = strspn(text, "0123456789");
	const gchar *rest = text + n;

	if (n == 0 || n > 3)
		return text;
	if (rest[0] == '.' && rest[1] == ' ')
		rest += 2;
	else if (g_str_has_prefix(rest, " - ") && strstr(rest + 3, " - ") != NULL)
		rest += 3;
	else if (text[0] == '0' && n > 1 && rest[0] == ' ' && rest[1] != '-')
		rest += 1;
	else
		return text;
	while (*rest == ' ')
		rest++;
	return *rest != '\0' ? rest : text;
}

gboolean
axis_books_no_person(const gchar *name)
{
	static const gchar *const never[] = { "anthology", "bestseller", "bestsellers", "books", "classics", "collection",
		"collections", "downloads", "ebook", "ebooks", "epub", "epubs", "fantasy", "fiction", "horror", "incoming",
		"kindle", "library", "misc", "mobi", "mysteries", "mystery", "novels", "omnibus", "pdf", "scifi", "series",
		"stories", "tales", "thriller", "thrillers", "trilogy", "unsorted", NULL };
	g_autofree gchar *bare = NULL;
	g_auto(GStrv) words = NULL;
	gsize n;
	guint i;

	if (axis_books_no_author(name))
		return TRUE;
	/* ("Ann Example (1950-2019)" is a person.) */
	n = strcspn(name, "([");
	bare = n > 0 ? g_strndup(name, n) : g_strdup(name);
	if (strpbrk(bare, "0123456789") != NULL)
		return TRUE;
	words = note_words(bare);
	for (i = 0; words[i] != NULL; i++) {
		if (g_strv_contains(never, words[i]))
			return TRUE;
	}
	return FALSE;
}

/* Whether the part @text of a name reads as a title rather than a person:
 * it is no person's (axis_books_no_person()), or has an article at its start
 * or end, or a colon. */
static gboolean
reads_as_title(const gchar *text)
{
	g_autofree gchar *lower = g_ascii_strdown(text, -1);

	return axis_books_no_person(text) || strchr(text, ':') != NULL || without_article(text) != text ||
		g_str_has_suffix(lower, ", the") || g_str_has_suffix(lower, ", a") || g_str_has_suffix(lower, ", an");
}

/* The number that @word is in digits, in letters ("six") or as a roman
 * numeral of i, v and x; %FALSE for any other word. */
static gboolean
word_number(
	const gchar *word,
	guint       *number
){
	g_autofree gchar *lower = g_ascii_strdown(word, -1);
	g_autofree gchar *key = NULL;

	*number = small_number(lower);
	if (*number > 0)
		return TRUE;
	/* (The key of a roman numeral is its digits.) */
	if (lower[strspn(lower, "ivx")] == '\0' || lower[strspn(lower, "0123456789")] == '\0')
		key = axis_release_title_key(lower);
	if (key == NULL || key[0] == '\0' || strlen(key) > 3 || key[strspn(key, "0123456789")] != '\0')
		return FALSE;
	*number = (guint)g_ascii_strtoull(key, NULL, 10);
	return TRUE;
}

/* The series and the number that @text, a series with a position at its
 * end, names ("Saltmere 06", "SALTMERE, THE 06", "Saltmere VI, The",
 * "Saltmere Book Six"): the series' key in *@series; %FALSE for any other
 * text. */
static gboolean
series_place(
	const gchar  *text,
	gchar       **series,
	guint        *number
){
	g_autofree gchar *copy = g_strstrip(g_strdup(text));
	gsize n = strlen(copy);
	gboolean placed = FALSE;

	*series = NULL;
	*number = 0;
	if (n > 5 && g_ascii_strcasecmp(copy + n - 5, ", the") == 0)
		copy[n - 5] = '\0';
	/* From its end: the number, then "Book", "Vol." or "#", if any. */
	for (;;) {
		const gchar *last;

		n = strlen(copy);
		while (n > 0 && strchr(" ,:.#-", copy[n - 1]) != NULL)
			copy[--n] = '\0';
		while (n > 0 && copy[n - 1] != ' ' && copy[n - 1] != '#')
			n--;
		last = copy + n;
		if (!placed) {
			if (n == 0 || !word_number(last, number))
				return FALSE;
			placed = TRUE;
		} else {
			g_autofree gchar *mark = g_ascii_strdown(last, -1);

			if (!position_mark(mark))
				break;
			if (n == 0)
				return FALSE;
		}
		copy[n] = '\0';
	}
	*series = part_key(copy, -1);
	return *series != NULL;
}

/* Whether @text holds a range of numbers ("Saltmere 1-3"): several books. */
static gboolean
holds_range(const gchar *text)
{
	const gchar *p;

	for (p = strchr(text, '-'); p != NULL; p = strchr(p + 1, '-')) {
		const gchar *before = p;
		const gchar *after = p + 1;

		while (before > text && before[-1] == ' ')
			before--;
		while (*after == ' ' || *after == '#')
			after++;
		if (before > text && g_ascii_isdigit(before[-1]) && g_ascii_isdigit(*after))
			return TRUE;
	}
	return FALSE;
}

/* Whether the words @text that a name has in brackets may tell another book
 * than the title before them: a volume ("Part 2", "II"), a sample, a comic,
 * an omnibus.  A version ("v5.0"), a note of the edition, a series and who
 * made the file do not. */
static gboolean
tells_another(const gchar *text)
{
	static const gchar *const pieces[] = { "sample", "excerpt", "extract", "preview", "comic", "play", "summary",
		"unfinished", NULL };
	g_auto(GStrv) words = NULL;
	guint i;

	if ((text[0] == 'v' || text[0] == 'V') && g_ascii_isdigit(text[1]) && strchr(text, '.') != NULL &&
	    text[1 + strspn(text + 1, "0123456789.")] == '\0')
		return FALSE;
	words = note_words(text);
	for (i = 0; words[i] != NULL; i++) {
		if (g_strv_contains(pieces, words[i]))
			return TRUE;
	}
	if (gathers(text) || other_form(text, "") || holds_range(text))
		return TRUE;
	if (names_position(text) || edition_note(text))
		return FALSE;
	for (i = 0; words[i] != NULL; i++) {
		if (position_mark(words[i]) || strpbrk(words[i], "0123456789") != NULL)
			return TRUE;
	}
	return only_volume(text);
}

void
axis_books_named_clear(AxisBooksNamed *named)
{
	g_clear_pointer(&named->title, g_free);
	g_clear_pointer(&named->author, g_free);
	g_clear_pointer(&named->series, g_free);
}

/* Takes the part @part (taken) of the name as its series and number; one
 * that is no series with one number ("Saltmere 01-03", "Saltmere Trilogy")
 * may tell several books. */
static void
take_series(
	AxisBooksNamed *named,
	gchar          *part
){
	if (holds_range(part) || (named->series == NULL && !series_place(part, &named->series, &named->number)))
		named->sure = FALSE;
	g_free(part);
}

/* "Grey - A Tale of Saltmere - Ann Example", as Axis names its files: the
 * author, the last part, in *@author, and the title, all before it, in
 * *@title, when the author is one of @authors and nothing in brackets is
 * between the two. */
static gboolean
title_then_author(
	const gchar  *text,
	const gchar  *authors,
	gchar       **author,
	gchar       **title
){
	const gchar *last = g_strrstr(text, " - ");
	g_autofree gchar *before = last != NULL ? g_strndup(text, (gsize)(last - text)) : NULL;
	g_auto(GStrv) parts = NULL;

	if (before == NULL || before[0] == '\0' || last[3] == '\0' || strpbrk(before, "([{") != NULL ||
	    strstr(before, " - ") == NULL || !author_fits(authors, last + 3))
		return FALSE;
	parts = g_strsplit(before, " - ", 2);
	g_free(*author);
	g_free(*title);
	*author = g_strstrip(g_strdup(last + 3));
	*title = g_strjoinv(": ", parts);
	return TRUE;
}

/* What follows the year of @title, for an author's books sorted by kind and
 * year ("Stories - 1999 - Grey"); %NULL for any other. */
static gchar *
after_kind_and_year(const gchar *title)
{
	const gchar *dash = strstr(title, " - ");
	const gchar *year = dash != NULL ? dash + 3 : NULL;

	if (year == NULL || dash == title || strspn(year, "0123456789") != 4 || !g_str_has_prefix(year + 4, " - ") ||
	    year[7] == '\0' || strcspn(title, "0123456789") < (gsize)(dash - title))
		return NULL;
	return g_strstrip(g_strdup(year + 7));
}

/* @text without what it has in brackets. */
static gchar *
outside_brackets(const gchar *text)
{
	GString *out = g_string_new(NULL);
	gchar close = '\0';

	for (; *text != '\0'; text++) {
		if (close == '\0' && strchr("([{", *text) != NULL)
			close = *text == '(' ? ')' : *text == '[' ? ']' : '}';
		else if (close == '\0')
			g_string_append_c(out, *text);
		else if (*text == close)
			close = '\0';
	}
	return g_strchomp(g_string_free(out, FALSE));
}

gboolean
axis_books_path_names_book(
	const gchar *path,
	const gchar *authors
){
	g_autofree gchar *author = NULL;
	g_autofree gchar *title = NULL;
	AxisBooksNamed named;
	gboolean names;

	axis_books_folder_names(path, &author, &title);
	names = axis_books_read_name(path, authors, &named) && (named.author != NULL || !axis_books_no_author(authors));
	axis_books_named_clear(&named);
	return names || (author != NULL && title != NULL);
}

gboolean
axis_books_read_name(
	const gchar    *path,
	const gchar    *authors,
	AxisBooksNamed *named
){
	g_autofree gchar *name = name_of(path);
	g_autoptr(AxisReleaseBook) book = NULL;
	g_autofree gchar *author = NULL;
	g_autofree gchar *title = NULL;
	g_autofree gchar *outside = NULL;
	const gchar *text;
	const gchar *dash;
	gboolean known = !axis_books_no_author(authors);
	gsize n;
	guint i;

	memset(named, 0, sizeof(*named));
	named->sure = TRUE;
	if (name == NULL)
		return FALSE;
	text = without_place(name);
	/* The reader of releases' names (axis-release-book.h). */
	book = axis_release_book_parse(text);
	if (book->refused != NULL || book->title == NULL)
		return FALSE;
	author = g_strdup(book->author);
	title = g_strdup(book->title);
	named->either_order = book->either_order;
	if (book->summary || book->study_guide || book->audio)
		named->sure = FALSE;
	for (i = 0; i < book->unknown->len; i++) {
		const gchar *words = g_ptr_array_index(book->unknown, i);

		if (tells_another(words))
			named->sure = FALSE;
		else if (names_position(words))
			take_series(named, g_strdup(words));
	}
	outside = outside_brackets(text);
	if (book->series != NULL)
		take_series(named, g_strdup_printf("%s %d", book->series, book->series_number));
	/* (That reader takes "Saltmere 01-03" for "Saltmere 01-", number 3.) */
	if (holds_range(text))
		named->sure = FALSE;

	/* A year outside brackets, which that reader takes off the end: the title
	 * itself ("Ann Example - 1931"), or a word of it that may tell it from
	 * another ("Harbor 1931"). */
	if (book->year != 0) {
		g_autofree gchar *year = g_strdup_printf("%d", book->year);
		g_autofree gchar *last = g_strdup_printf(" - %s", year);

		if (g_str_has_suffix(outside, last)) {
			if (author == NULL)
				author = g_steal_pointer(&title);
			else
				take_series(named, g_steal_pointer(&title));
			title = g_steal_pointer(&year);
			named->either_order = FALSE;
		} else if (strstr(outside, year) != NULL) {
			named->sure = FALSE;
		}
	}

	/* "[SALTMERE 06] - Title" and "Title - [SALTMERE 06]": a part in
	 * brackets that is a series is no author and no title.  Without brackets
	 * ("Saltmere 06 - Title"), it is one unless the other part is the
	 * author. */
	if (author != NULL && names_position(author) &&
	    (text[0] == '[' || !named->either_order || !(known ? author_fits(authors, title) : !reads_as_title(title)))) {
		take_series(named, g_steal_pointer(&author));
		named->either_order = FALSE;
	} else if (named->either_order && names_position(title) && strstr(text, " - [") != NULL) {
		take_series(named, g_steal_pointer(&title));
		title = g_steal_pointer(&author);
		named->either_order = FALSE;
	}
	/* "03 - Title", "1999 - Title" after the author; "Author - Title" after
	 * the series. */
	n = strspn(title, "0123456789");
	if (author != NULL && !named->either_order && n > 0 && n <= 4 && g_str_has_prefix(title + n, " - ") &&
	    title[n + 3] != '\0') {
		gchar *rest = g_strdup(title + n + 3);

		g_free(title);
		title = rest;
	}
	dash = strstr(title, " - ");
	if (author == NULL && dash != NULL && dash != title && dash[3] != '\0') {
		gchar *rest = g_strdup(dash + 3);

		author = g_strndup(title, (gsize)(dash - title));
		g_free(title);
		title = rest;
		named->either_order = TRUE;
	}

	/* "Unknown - Title". */
	if (named->either_order && (axis_books_no_author(author) || axis_books_no_author(title))) {
		if (!axis_books_no_author(author)) {
			g_free(title);
			title = g_steal_pointer(&author);
		}
		g_clear_pointer(&author, g_free);
		named->either_order = FALSE;
	}
	/* Which of two parts is the author: the one the file names, the one that
	 * can be a person's, the one written "Last, First". */
	if (named->either_order) {
		g_autofree gchar *first = axis_books_author_natural(author);
		g_autofree gchar *second = axis_books_author_natural(title);
		gboolean by_first = known && author_fits(authors, author);
		gboolean by_second = known && author_fits(authors, title);

		if (by_first == by_second) {
			by_first = !reads_as_title(author);
			by_second = !reads_as_title(title);
		}
		if (by_first == by_second && by_first) {
			by_first = strcmp(first, author) != 0;
			by_second = strcmp(second, title) != 0;
		}
		if (by_first != by_second) {
			named->either_order = FALSE;
			if (by_second) {
				gchar *swap = author;

				author = title;
				title = swap;
			}
		}
	}
	/* The author the file names is the last part, and what was taken for one
	 * starts the title. */
	if (known && (author == NULL || !author_fits(authors, author)) && title_then_author(text, authors, &author, &title)) {
		g_clear_pointer(&named->series, g_free);
		named->number = 0;
		named->either_order = FALSE;
	}
	if (author != NULL && !named->either_order) {
		gchar *rest = after_kind_and_year(title);

		if (rest != NULL) {
			g_free(title);
			title = rest;
		}
		/* A number is no author. */
		if (author[strcspn(author, "0123456789")] != '\0' && axis_books_no_person(author))
			g_clear_pointer(&author, g_free);
	}
	{
		g_autofree gchar *cleaned = axis_books_clean_title(title, author);

		named->title = axis_books_bare_title(cleaned);
	}
	named->author = author != NULL && !axis_books_no_author(author) ? axis_books_first_author(author) : NULL;
	named->either_order = named->either_order && named->author != NULL;
	/* (Words such as "(Complete Series)" cut off the title.) */
	if (book->pack && named->title != NULL && strstr(named->title, book->pack_words) == NULL)
		named->sure = FALSE;
	return named->title != NULL && named->title[0] != '\0';
}

/* Whether @title, what a file gives as its title, is only the series and the
 * number that its name gives too ("Saltmere VI, The" beside "[SALTMERE, THE
 * 06]"): no title. */
static gboolean
only_place(
	const gchar          *title,
	const AxisBooksNamed *named
){
	g_autofree gchar *series = NULL;
	guint number = 0;

	return named->series != NULL && series_place(title, &series, &number) && number == named->number &&
		strcmp(series, named->series) == 0;
}

/* "23. Grey by Ann Example", and without a place in a list when @plain:
 * the title and the author of a folder's name @text. */
static gboolean
title_by_author(
	const gchar  *text,
	gboolean      plain,
	gchar       **author,
	gchar       **title
){
	const gchar *rest = without_place(text);
	const gchar *by = g_strrstr(rest, " by ");

	if ((rest == text && !plain) || by == NULL || by == rest || by[4] == '\0' || reads_as_title(by + 4))
		return FALSE;
	*title = g_strstrip(g_strndup(rest, (gsize)(by - rest)));
	*author = g_strstrip(g_strdup(by + 4));
	return TRUE;
}

void
axis_books_folder_names(
	const gchar  *path,
	gchar       **author,
	gchar       **title
){
	g_auto(GStrv) parts = NULL;
	guint n;

	*author = NULL;
	*title = NULL;
	if (path == NULL)
		return;
	parts = g_strsplit(path, "/", -1);
	n = g_strv_length(parts);
	if (n >= 2) {
		g_autofree gchar *parent = axis_library_name_display(parts[n - 2]);
		g_autofree gchar *above = n >= 3 ? axis_library_name_display(parts[n - 3]) : NULL;
		g_autofree gchar *name = name_of(path);
		g_autofree gchar *own = above != NULL ? g_strdup_printf("%s - %s", parent, above) : NULL;
		const gchar *dash = strstr(parent, " - ");

		if (own != NULL && g_strcmp0(name, own) == 0) {
			g_auto(GStrv) halves = g_strsplit(parent, " - ", 2);

			/* "Ann Example/Grey - A Tale/Grey - A Tale - Ann Example.epub": as
			 * Axis files "Grey: A Tale", for a name has no colon. */
			*author = g_steal_pointer(&above);
			*title = g_strjoinv(": ", halves);
		} else if (title_by_author(parent, FALSE, author, title)) {
			/* (Both set.) */
		} else if (dash != NULL && dash != parent && dash[3] != '\0') {
			*author = g_strstrip(g_strndup(parent, (gsize)(dash - parent)));
			*title = g_strstrip(g_strdup(dash + 3));
		} else if (n >= 3) {
			*author = g_steal_pointer(&above);
			*title = g_strdup(parent);
		}
		/* A pack's or a list's folder ("Top 100 Tales of the Sea") is no
		 * author. */
		if (*author != NULL && axis_books_no_person(*author))
			g_clear_pointer(author, g_free);
		if (*author == NULL) {
			g_clear_pointer(title, g_free);
			(void)title_by_author(parent, TRUE, author, title);
		}
	}
	if (*title != NULL && (*title)[0] == '\0')
		g_clear_pointer(title, g_free);
}

gchar *
axis_books_first_author(const gchar *authors)
{
	g_autofree gchar *rest = NULL;
	g_autofree gchar *segment = NULL;
	g_autofree gchar *natural = NULL;
	const gchar *comma;
	gsize n;

	if (authors == NULL)
		return NULL;
	/* Names joined by ";" or "&" are several authors; the first is the one
	 * (stray separators around a name are no matter). */
	rest = trim_name(authors);
	for (n = 0; rest[n] != '\0' && rest[n] != ';' && rest[n] != '&'; n++)
		;
	{
		g_autofree gchar *cut = g_strndup(rest, n);

		segment = trim_name(cut);
	}
	if (segment[0] == '\0')
		return NULL;
	/* One author written "Last, First" is that author, not two. */
	natural = axis_books_author_natural(segment);
	if (strcmp(natural, segment) != 0)
		return g_steal_pointer(&natural);
	comma = strchr(segment, ',');
	return comma != NULL ? g_strstrip(g_strndup(segment, (gsize)(comma - segment))) : g_strdup(segment);
}

gchar *
axis_books_said_label(
	const gchar *title,
	const gchar *authors
){
	if (title != NULL && authors != NULL)
		return g_strdup_printf("\"%s\" by %s", title, authors);
	if (title != NULL)
		return g_strdup_printf("\"%s\"", title);
	return g_strdup("a book it does not name");
}

/* Whether the folders' names are the file's: it gives no title of its own,
 * or they fit its title and, when it names authors, its authors.  A
 * folder's names never override what a file says of itself. */
static gboolean
folders_fit(
	const AxisBooksSaid *said,
	const gchar         *dir_author,
	const gchar         *dir_title
){
	g_autofree gchar *cleaned = NULL;
	g_autofree gchar *bare = NULL;
	g_autofree gchar *dir_bare = NULL;

	if (dir_author == NULL || dir_title == NULL)
		return FALSE;
	if (said->title == NULL)
		return TRUE;
	cleaned = axis_books_clean_title(said->title, said->authors);
	/* As written, else both (the file's own words) without a note of the
	 * edition. */
	bare = axis_books_bare_title(cleaned);
	dir_bare = axis_books_bare_title(dir_title);
	return (axis_books_title_fits(cleaned, dir_title) || axis_books_title_fits(bare, dir_bare)) &&
		(said->authors == NULL || author_fits(said->authors, dir_author));
}

gboolean
axis_books_match(
	AxisBooks                  *self,
	AxisDbConn                 *conn,
	const AxisMetaProviderInfo *provider,
	const AxisBooksSaid        *said,
	gint64                     *title_id,
	GArray                     *fit,
	AxisBooksFound             *found,
	AxisBooksMatchHow          *how,
	GError                    **error
){
	return axis_books_match_full(self, conn, provider, said, title_id, fit, found, how, NULL, error);
}

/* The reason in @why (taken) given out when the file is left for no answer
 * (@found), and freed otherwise. */
static void
give_problem(
	AxisBooksFound   found,
	gchar           *why,
	gchar          **problem
){
	if (problem != NULL && found == AXIS_BOOKS_FOUND_NO_ANSWER) {
		*problem = why;
		return;
	}
	g_free(why);
}

static gboolean
match(
	AxisBooks                  *self,
	AxisDbConn                 *conn,
	const AxisMetaProviderInfo *provider,
	const AxisBooksSaid        *said,
	gint64                     *title_id,
	GArray                     *fit,
	AxisBooksFound             *found,
	AxisBooksMatchHow          *how,
	gchar                     **problem,
	GError                    **error
);

gboolean
axis_books_match_full(
	AxisBooks                  *self,
	AxisDbConn                 *conn,
	const AxisMetaProviderInfo *provider,
	const AxisBooksSaid        *said,
	gint64                     *title_id,
	GArray                     *fit,
	AxisBooksFound             *found,
	AxisBooksMatchHow          *how,
	gchar                     **problem,
	GError                    **error
){
	g_autofree gchar *what = NULL;
	gchar *why = NULL;
	gboolean ok;

	if (problem != NULL)
		*problem = NULL;
	ok = match(self, conn, provider, said, title_id, fit, found, how, &what, error);
	if (what != NULL && provider != NULL)
		why = g_strdup_printf("%s's answer about this file %s", provider->label, what);
	give_problem(ok ? *found : AXIS_BOOKS_FOUND_NONE, why, problem);
	return ok;
}

/* The title that starts the ISBN's work and the file's alike: the ISBN's
 * work may be a longer or a differently written form of the file's ("Grey
 * and Other Stories", "Grey 3"), which a person tells apart. */
static gboolean
starts_alike(
	AxisDbConn   *conn,
	gint64        title_id,
	const gchar  *title,
	gboolean     *alike,
	GError      **error
){
	g_autoptr(AxisDbResult) work = NULL;
	g_autofree gchar *id = int_text(title_id);
	g_autofree gchar *key = title != NULL ? part_key(title, -1) : NULL;
	g_autofree gchar *number = axis_books_other_number(title);
	g_autofree gchar *other_key = number != NULL ? part_key(number, -1) : NULL;
	g_autofree gchar *work_key = NULL;
	const gchar *params[1];

	*alike = TRUE;
	params[0] = id;
	if (!axis_db_conn_exec(conn, "SELECT title FROM meta_title WHERE id = $1::bigint", 1, params, &work, error))
		return FALSE;
	if (axis_db_result_get_n_rows(work) != 1 || key == NULL)
		return TRUE;
	work_key = part_key(axis_db_result_get_text(work, 0, 0), -1);
	*alike = work_key == NULL || strncmp(work_key, key, MIN(strlen(key), 8)) == 0 ||
		(other_key != NULL && strncmp(work_key, other_key, MIN(strlen(other_key), 8)) == 0);
	return TRUE;
}

/* When nothing fits the file's title and author as it gives them: its title
 * without the series that starts it ("Saltmere 2 - Grey" is "Grey"), and
 * then the two swapped, for a file that gives its author as its title
 * ("Ann Example" by "Grey"): taken only for a work with exactly that title
 * by an author of exactly that name.  *@title and *@by: what then fits
 * (%NULL: as the file gives it).  An answer to one of these that cannot be
 * read finds nothing: the file's own words were answered, and a person may
 * choose; a provider that does not answer at all is asked again later. */
static gboolean
search_otherwise(
	AxisBooks                  *self,
	AxisDbConn                 *conn,
	const AxisMetaProviderInfo *provider,
	const AxisBooksSaid        *said,
	const gchar                *cleaned,
	const gchar                *author,
	GArray                     *fit,
	GArray                     *near,
	gchar                     **title,
	gchar                     **by,
	gboolean                   *answered,
	GError                    **error
){
	g_autofree gchar *unread = NULL;
	g_autofree gchar *after = axis_books_title_after_series(cleaned);
	g_autofree gchar *name = NULL;
	g_autofree gchar *swapped = NULL;
	gint64 chosen = 0;
	gboolean only_other = FALSE;

	if (after != NULL && author != NULL) {
		if (!search_file(self, conn, provider, after, author, fit, near, answered, &unread, error))
			return FALSE;
		*answered = *answered || unread != NULL;
		if (!*answered)
			return TRUE;
		if (fit->len > 0) {
			*title = g_steal_pointer(&after);
			return TRUE;
		}
	}
	name = !axis_books_no_author(said->authors) ? axis_books_swapped_author(said->title) : NULL;
	if (name == NULL)
		return TRUE;
	{
		g_autofree gchar *whole = axis_books_clean_title(said->authors, NULL);

		swapped = axis_books_bare_title(whole);
	}
	g_clear_pointer(&unread, g_free);
	if (!search_file(self, conn, provider, swapped, name, fit, NULL, answered, &unread, error))
		return FALSE;
	*answered = *answered || unread != NULL;
	if (!*answered)
		return TRUE;
	if (!settle(conn, provider, swapped, name, TRUE, fit, &chosen, &only_other, error))
		return FALSE;
	g_array_set_size(fit, 0);
	if (chosen > 0) {
		g_array_append_val(fit, chosen);
		*title = g_steal_pointer(&swapped);
		*by = g_steal_pointer(&name);
	}
	return TRUE;
}

/* Which of the works @from are exactly @title by exactly @author, in
 * *@chosen (settle(), by the whole name), and @from added to @near after it;
 * with @exact, that one alone. */
static gboolean
offer_named(
	AxisDbConn                 *conn,
	const AxisMetaProviderInfo *provider,
	const gchar                *title,
	const gchar                *author,
	const GArray               *from,
	gboolean                    exact,
	GArray                     *near,
	gint64                     *chosen,
	GError                    **error
){
	gboolean only_other = FALSE;
	guint i;

	if (!settle(conn, provider, title, author, TRUE, from, chosen, &only_other, error))
		return FALSE;
	if (*chosen > 0)
		add_work(near, *chosen);
	for (i = 0; !exact && i < from->len; i++)
		add_work(near, g_array_index(from, gint64, i));
	return TRUE;
}

/*
 * The file's own name, after its own words: the works that fit the title and
 * the author it gives (@author, nullable, when it gives none) are added to
 * @near.  *@chosen: the one the file is beyond doubt.  The name never
 * overrides the file: that is only for one that gives no title, or as its
 * title only the series and the number that the name gives too, whose
 * authors are not others than the name's, and only the one work with exactly
 * that title by exactly that author.
 */
static gboolean
search_name(
	AxisBooks                  *self,
	AxisDbConn                 *conn,
	const AxisMetaProviderInfo *provider,
	const AxisBooksSaid        *said,
	const AxisBooksNamed       *named,
	const gchar                *author,
	GArray                     *near,
	guint                      *more,
	gint64                     *chosen,
	gboolean                   *answered,
	GError                    **error
){
	g_autoptr(GArray) works = g_array_new(FALSE, FALSE, sizeof(gint64));
	g_autoptr(GArray) close = g_array_new(FALSE, FALSE, sizeof(gint64));
	const gchar *by = named->author != NULL ? named->author : author;
	gint64 first = 0;
	gint64 second = 0;
	guint i;

	*chosen = 0;
	*answered = TRUE;
	if (by == NULL || *more >= MORE_LOOKUPS)
		return TRUE;
	if (!search_more(self, conn, provider, NULL, named->title, by, works, close, more, answered, error))
		return FALSE;
	if (!*answered)
		return TRUE;
	if (!offer_named(conn, provider, named->title, by, works, named->either_order, near, &first, error))
		return FALSE;
	/* "A - B" that nothing tells apart: the same words asked for, which the
	 * store has answered now, read the other way around. */
	if (named->either_order) {
		g_autofree gchar *asked = axis_books_query_author(by);
		g_autofree gchar *words = g_strdup_printf("%s %s", named->title, asked);
		g_autofree gchar *other = axis_books_first_author(named->title);

		g_array_set_size(works, 0);
		if (other != NULL && (!search_more(self, conn, provider, words, named->author, other, works, NULL, more,
		        answered, error) ||
		    !offer_named(conn, provider, named->author, other, works, TRUE, near, &second, error)))
			return FALSE;
		if (!*answered)
			return TRUE;
	}
	for (i = 0; i < close->len; i++)
		add_work(near, g_array_index(close, gint64, i));
	if (!named->sure || (first > 0 && second > 0 && first != second) ||
	    (said->title != NULL && !only_place(said->title, named)))
		return TRUE;
	by = first > 0 ? by : named->title;
	if (axis_books_no_author(said->authors) || author_fits(said->authors, by))
		*chosen = first > 0 ? first : second;
	return TRUE;
}

/* "A - B" told apart by what the file or its folder gives as its title,
 * @title (nullable). */
static void
tell_order(
	AxisBooksNamed *named,
	const gchar    *title
){
	gboolean first;
	gboolean second;

	if (!named->either_order || title == NULL)
		return;
	first = axis_books_title_fits(title, named->author);
	second = axis_books_title_fits(title, named->title);
	if (first == second)
		return;
	if (first) {
		gchar *swap = named->title;

		named->title = named->author;
		named->author = axis_books_first_author(swap);
		g_free(swap);
	}
	named->either_order = FALSE;
}

/* Whether the name of a file that says nothing gives another book than its
 * folder: another title in the folder's series or by the folder's author, or
 * the folder's title with another number ("Saltmere 3" in "Ann
 * Example/Saltmere"). */
static gboolean
name_contradicts(
	const AxisBooksNamed *named,
	const gchar          *dir_author,
	const gchar          *dir_title
){
	g_autofree gchar *key = part_key(named->title, -1);
	g_autofree gchar *dir_key = part_key(dir_title, -1);
	g_autofree gchar *marks = NULL;
	g_autofree gchar *dir_marks = NULL;

	if (named->either_order || (named->series == NULL && (named->author == NULL ||
	        !author_fits(dir_author, named->author))) || key == NULL || dir_key == NULL ||
	    axis_books_title_fits(named->title, dir_title))
		return FALSE;
	marks = number_marks(named->title, key);
	dir_marks = number_marks(dir_title, dir_key);
	return strstr(key, dir_key) == NULL || strcmp(marks, dir_marks) != 0;
}

/* The works a person is asked about for a file whose ISBN is another book's
 * than it says, in @fit: the ISBN's work, then those that fit and those that
 * come close.  The ISBN's work is last when it is only a guide or another
 * form of the book (@other); a work that holds the two books the file names
 * (@pair) is first. */
static void
offer_for_isbn(
	GArray       *fit,
	const GArray *near,
	gint64        isbn_work,
	gint64        chosen,
	gboolean      other,
	gboolean      pair
){
	g_autoptr(GArray) all = g_array_new(FALSE, FALSE, sizeof(gint64));
	guint i;

	for (i = 0; pair && i < near->len; i++)
		add_work(all, g_array_index(near, gint64, i));
	if (!other)
		add_work(all, isbn_work);
	else if (chosen > 0)
		add_work(all, chosen);
	for (i = 0; i < fit->len; i++)
		add_work(all, g_array_index(fit, gint64, i));
	for (i = 0; i < near->len; i++)
		add_work(all, g_array_index(near, gint64, i));
	add_work(all, isbn_work);
	g_array_set_size(fit, 0);
	g_array_append_vals(fit, all->data, all->len);
}

/* The second of the two books that the file's title @title names, when the
 * first is the work @title_id ("Lantern Hours" of "Grey & Lantern Hours",
 * for "Grey"); %NULL in *@second otherwise. */
static gboolean
second_of_pair(
	AxisDbConn   *conn,
	gint64        title_id,
	const gchar  *title,
	gchar       **first,
	gchar       **second,
	GError      **error
){
	g_autoptr(AxisDbResult) work = NULL;
	g_autofree gchar *id = int_text(title_id);
	const gchar *params[1];

	*first = NULL;
	*second = NULL;
	params[0] = id;
	if (!axis_db_conn_exec(conn, "SELECT title FROM meta_title WHERE id = $1::bigint", 1, params, &work, error))
		return FALSE;
	if (axis_db_result_get_n_rows(work) != 1)
		return TRUE;
	*first = axis_books_clean_title(axis_db_result_get_text(work, 0, 0), NULL);
	*second = half_after(title, *first);
	return TRUE;
}

static gboolean
match(
	AxisBooks                  *self,
	AxisDbConn                 *conn,
	const AxisMetaProviderInfo *provider,
	const AxisBooksSaid        *said,
	gint64                     *title_id,
	GArray                     *fit,
	AxisBooksFound             *found,
	AxisBooksMatchHow          *how,
	gchar                     **problem,
	GError                    **error
){
	g_autofree gchar *author = !axis_books_no_author(said->authors) ? axis_books_first_author(said->authors) : NULL;
	g_autofree gchar *cleaned = axis_books_clean_title(said->title, said->authors);
	g_autofree gchar *dir_author = NULL;
	g_autofree gchar *dir_title = NULL;
	g_autofree gchar *fit_title = NULL;
	g_autofree gchar *fit_author = NULL;
	g_autoptr(GArray) near = g_array_new(FALSE, FALSE, sizeof(gint64));
	g_auto(AxisBooksNamed) named = { 0 };
	gboolean has_name;
	gboolean answered = TRUE;
	gboolean by_folders;
	gboolean other_thing;
	gboolean folders_last;
	gboolean fits = FALSE;
	gboolean other = FALSE;
	gboolean pair = FALSE;
	gboolean only_other = FALSE;
	gint64 isbn_work = 0;
	gint64 chosen = 0;
	guint more = 0;
	guint round;

	*title_id = 0;
	*found = AXIS_BOOKS_FOUND_NONE;
	*how = AXIS_BOOKS_BY_NONE;
	if (said->use_folders)
		axis_books_folder_names(said->path, &dir_author, &dir_title);
	by_folders = folders_fit(said, dir_author, dir_title);
	/* A file that says nothing of itself, whose own name says that it is
	 * something else than the book its folders name (a map, errata, a
	 * guide): neither its folders nor its name make it a book; the folders'
	 * book is only offered (attack on Books, part A, finding 1b). */
	other_thing = said->title == NULL && said->isbn == NULL && said->path != NULL &&
		axis_books_name_tells_other(said->path, dir_title);
	if (other_thing)
		by_folders = FALSE;
	has_name = axis_books_read_name(said->path, author != NULL ? said->authors : dir_author, &named);
	if (has_name && other_thing)
		named.sure = FALSE;
	if (has_name)
		tell_order(&named, cleaned != NULL ? cleaned : dir_title);
	/* A file that names no author ("Unknown"): the one its own name gives
	 * beside its title ("008 Grey - Ann Example.epub"). */
	if (author == NULL)
		author = axis_books_name_author(said->path, cleaned);
	/* 1. An ISBN the file gives, when its work is the one the file says; or,
	 * for a file whose title is only a series and a number, when it has
	 * exactly the title and the author that the file's name gives. */
	if (said->isbn != NULL) {
		if (!by_isbn(self, conn, provider, said, &isbn_work, &fits, &other, &answered, problem, error))
			return FALSE;
		if (isbn_work > 0 && !fits && has_name && named.sure && !named.either_order && only_place(said->title, &named) &&
		    (named.author == NULL || author == NULL || author_fits(said->authors, named.author))) {
			g_autoptr(GArray) one = g_array_new(FALSE, FALSE, sizeof(gint64));

			g_array_append_val(one, isbn_work);
			if (!settle(conn, provider, named.title, named.author != NULL ? named.author : author, TRUE, one, &chosen,
			        &only_other, error))
				return FALSE;
			fits = chosen > 0;
			chosen = 0;
		}
		if (isbn_work > 0 && fits) {
			*title_id = isbn_work;
			*found = AXIS_BOOKS_FOUND_ONE;
			*how = AXIS_BOOKS_BY_ISBN;
			return TRUE;
		}
		if (isbn_work <= 0 && !answered) {
			*found = AXIS_BOOKS_FOUND_NO_ANSWER;
			return TRUE;
		}
	}
	/* 2. Another identifier the store knows, when its work is the file's. */
	if (isbn_work <= 0 && said->identifiers != NULL) {
		gint64 work = 0;

		if (!by_identifier(conn, said, &work, error))
			return FALSE;
		if (work > 0) {
			*title_id = work;
			*found = AXIS_BOOKS_FOUND_ONE;
			*how = AXIS_BOOKS_BY_IDENTIFIER;
			return TRUE;
		}
	}
	if (provider == NULL) {
		/* Nothing more can be told without a provider. */
		if (isbn_work > 0) {
			g_array_append_val(fit, isbn_work);
			*found = AXIS_BOOKS_FOUND_ISBN_DIFFERS;
		} else if (said->title != NULL || by_folders || has_name) {
			*found = AXIS_BOOKS_FOUND_NO_ANSWER;
		}
		return TRUE;
	}
	/* 3. Its title and authors (the author its name or its folder gives when
	 * it names none: the title that has to fit is still the file's own). */
	if (author == NULL)
		author = g_strdup(dir_author);
	if (said->title != NULL) {
		g_autofree gchar *number = author != NULL ? axis_books_other_number(cleaned) : NULL;

		if (author != NULL && !search_file(self, conn, provider, cleaned, author, fit, near, &answered, problem, error))
			return FALSE;
		/* A title that is a number, which no one work has as the file writes
		 * it: asked for the other way too ("1931", "Nineteen Thirty-One"). */
		if (answered && number != NULL) {
			if (!settle(conn, provider, cleaned, author, FALSE, fit, &chosen, &only_other, error))
				return FALSE;
			if (chosen <= 0 && (fit->len != 1 || only_other || isbn_work > 0) &&
			    !search_more(self, conn, provider, NULL, number, author, fit, near, &more, &answered, error))
				return FALSE;
		}
		if (answered && fit->len == 0 &&
		    !search_otherwise(self, conn, provider, said, cleaned, author, fit, near, &fit_title, &fit_author, &answered,
		        error))
			return FALSE;
		if (!answered) {
			*found = AXIS_BOOKS_FOUND_NO_ANSWER;
			return TRUE;
		}
		if (fit->len > 0) {
			*how = AXIS_BOOKS_BY_TITLE;
			if (!settle(conn, provider, fit_title != NULL ? fit_title : cleaned, fit_author != NULL ? fit_author :
			        author, FALSE, fit, &chosen, &only_other, error))
				return FALSE;
		}
	}
	/* Two books in one file, whose ISBN is that of the first alone: the work
	 * that holds both is offered. */
	if (isbn_work > 0 && chosen <= 0 && cleaned != NULL && author != NULL && !said->only_certain) {
		g_autofree gchar *first = NULL;
		g_autofree gchar *second = NULL;
		gboolean told = TRUE;

		if (!second_of_pair(conn, isbn_work, cleaned, &first, &second, error))
			return FALSE;
		pair = second != NULL;
		if (pair && near->len == 0) {
			g_autofree gchar *both = g_strdup_printf("%s / %s", first, second);

			/* (Without an answer, nothing more is offered.) */
			if (!search_more(self, conn, provider, NULL, both, author, near, near, &more, &told, error))
				return FALSE;
		}
	}
	/* 4. The file's own name and its folders' names, after the file's own
	 * words, when they are its.  The folders come first when they say what
	 * the file or its name does; for a file that says nothing and whose name
	 * gives another title than its folder, the name does, and the folder's
	 * book is only offered. */
	folders_last = has_name && by_folders && said->title == NULL && name_contradicts(&named, dir_author, dir_title);
	for (round = 0; round < 2 && fit->len == 0 && chosen <= 0; round++) {
		if ((round == 0) != folders_last) {
			g_autofree gchar *dir_clean = by_folders ? axis_books_clean_title(dir_title, dir_author) : NULL;

			if (!by_folders)
				continue;
			if (!search_file(self, conn, provider, dir_clean, dir_author, fit, near, &answered, problem, error))
				return FALSE;
			if (fit->len > 0 && folders_last) {
				if (!offer_named(conn, provider, dir_clean, dir_author, fit, FALSE, near, &chosen, error))
					return FALSE;
				g_array_set_size(fit, 0);
				chosen = 0;
			} else if (fit->len > 0) {
				*how = said->title != NULL ? AXIS_BOOKS_BY_TITLE : AXIS_BOOKS_BY_FOLDERS;
				if (!settle(conn, provider, dir_clean, dir_author, FALSE, fit, &chosen, &only_other, error))
					return FALSE;
			}
		} else if (has_name && (said->title == NULL || only_place(said->title, &named) || (near->len == 0 &&
		           (!axis_books_title_fits(cleaned, named.title) ||
		            (named.author != NULL && author != NULL && !author_fits(author, named.author)))))) {
			if (!search_name(self, conn, provider, said, &named, author, near, &more, &chosen, &answered, error))
				return FALSE;
			if (chosen > 0 && isbn_work > 0)
				chosen = 0;	/* (Its ISBN is another book's: offered.) */
			else if (chosen > 0)
				*how = AXIS_BOOKS_BY_NAME;
		}
		if (!answered) {
			*found = AXIS_BOOKS_FOUND_NO_ANSWER;
			return TRUE;
		}
	}
	/* 5. Nothing at all: a slip of the pen in its title, which the author's
	 * own books may show. */
	if (chosen <= 0 && fit->len == 0 && near->len == 0 && isbn_work <= 0 && !said->only_certain) {
		const gchar *title = cleaned != NULL ? cleaned : has_name ? named.title : NULL;
		const gchar *by = author != NULL ? author : has_name && !named.either_order ? named.author : NULL;
		g_autofree gchar *key = title != NULL ? part_key(title, -1) : NULL;
		g_autofree gchar *words = by != NULL ? axis_books_query_author(by) : NULL;
		gboolean told = TRUE;

		/* (Without an answer, nothing more is offered.) */
		if (key != NULL && g_utf8_strlen(key, -1) >= 8 && words != NULL &&
		    !search_more(self, conn, provider, words, title, by, near, near, &more, &told, error))
			return FALSE;
	}
	/* An ISBN of another book than the file says.  Its work is the file's
	 * after all when it is the one that the title and the author, read
	 * otherwise, are.  Else the ISBN is another printing's or a mistake when
	 * one work has exactly the file's title and author, the file's own name
	 * says the same, and the ISBN's work does not start alike and is no guide
	 * or other form of the book.  Otherwise a person chooses. */
	if (isbn_work > 0) {
		const gchar *title = fit_title != NULL ? fit_title : cleaned;
		gboolean alike = TRUE;

		if (chosen > 0 && chosen != isbn_work && !other &&
		    name_agrees(said->path, title, fit_author != NULL ? fit_author : author) &&
		    !starts_alike(conn, isbn_work, title, &alike, error))
			return FALSE;
		if (chosen > 0 && (chosen == isbn_work || !alike)) {
			*title_id = chosen;
			*found = AXIS_BOOKS_FOUND_ONE;
			*how = chosen == isbn_work ? AXIS_BOOKS_BY_ISBN : AXIS_BOOKS_BY_TITLE;
			return TRUE;
		}
		offer_for_isbn(fit, near, isbn_work, chosen, other, pair);
		*found = AXIS_BOOKS_FOUND_ISBN_DIFFERS;
		*how = AXIS_BOOKS_BY_NONE;
		return TRUE;
	}
	if (chosen > 0 || (fit->len == 1 && !only_other)) {
		*title_id = chosen > 0 ? chosen : g_array_index(fit, gint64, 0);
		*found = AXIS_BOOKS_FOUND_ONE;
	} else if (fit->len > 0) {
		*found = AXIS_BOOKS_FOUND_SEVERAL;
	} else if (near->len > 0) {
		g_array_append_vals(fit, near->data, near->len);
		*found = AXIS_BOOKS_FOUND_NEAR;
	} else if (dir_author != NULL && dir_title != NULL && !by_folders) {
		/* Its folders name another book than it says it is: offered, never
		 * taken (a provider that does not answer now only offers nothing). */
		if (!search(self, conn, provider, NULL, dir_title, dir_author, fit, NULL, &answered, NULL, NULL, error))
			return FALSE;
		if (!answered)
			g_array_set_size(fit, 0);
		*found = AXIS_BOOKS_FOUND_FOLDER_DIFFERS;
		*how = AXIS_BOOKS_BY_NONE;
	}
	if (*found != AXIS_BOOKS_FOUND_ONE && *found != AXIS_BOOKS_FOUND_SEVERAL)
		*how = AXIS_BOOKS_BY_NONE;
	return TRUE;
}

/* Whether @title is the title @other as the file @cleaned gives it: whole,
 * without a note of its edition, or after its series, on either side. */
static gboolean
gives_title(
	const gchar *cleaned,
	const gchar *title
){
	g_autofree gchar *bare = axis_books_bare_title(cleaned);

	return cleaned != NULL && (axis_books_title_fits(cleaned, title) || axis_books_title_fits(bare, title) ||
		axis_books_title_ends_with(bare, title) || axis_books_title_ends_with(title, bare));
}

AxisBooksWhy
axis_books_why_offered(
	const AxisBooksSaid *said,
	const gchar         *title,
	gboolean             isbn
){
	g_autofree gchar *cleaned = axis_books_clean_title(said->title, said->authors);
	g_autofree gchar *dir_author = NULL;
	g_autofree gchar *dir_title = NULL;
	g_auto(AxisBooksNamed) named = { 0 };

	if (isbn)
		return AXIS_BOOKS_WHY_ISBN;
	if (title == NULL)
		return AXIS_BOOKS_WHY_SEARCH;
	if (gives_title(cleaned, title))
		return AXIS_BOOKS_WHY_TITLE;
	if (axis_books_title_pair(cleaned, title))
		return AXIS_BOOKS_WHY_BOTH;
	if (cleaned != NULL && axis_books_title_slip(cleaned, title))
		return AXIS_BOOKS_WHY_SLIP;
	axis_books_folder_names(said->path, &dir_author, &dir_title);
	/* (Which of two parts is the title may not be told.) */
	if (axis_books_read_name(said->path, !axis_books_no_author(said->authors) ? said->authors : dir_author, &named) &&
	    (axis_books_title_fits(named.title, title) || axis_books_title_slip(named.title, title) ||
	     (named.either_order && axis_books_title_fits(named.author, title))))
		return AXIS_BOOKS_WHY_NAME;
	if (dir_title != NULL && axis_books_title_fits(dir_title, title))
		return AXIS_BOOKS_WHY_FOLDERS;
	return AXIS_BOOKS_WHY_SEARCH;
}

gchar *
axis_books_search_words(const AxisBooksSaid *said)
{
	g_autofree gchar *author = !axis_books_no_author(said->authors) ? axis_books_first_author(said->authors) : NULL;
	g_autofree gchar *cleaned = axis_books_clean_title(said->title, said->authors);
	g_autofree gchar *title = axis_books_bare_title(cleaned);
	g_autofree gchar *dir_author = NULL;
	g_autofree gchar *dir_title = NULL;
	g_autofree gchar *asked = NULL;
	g_auto(AxisBooksNamed) named = { 0 };
	gboolean has_name;
	glong room;

	axis_books_folder_names(said->path, &dir_author, &dir_title);
	has_name = axis_books_read_name(said->path, author != NULL ? said->authors : dir_author, &named);
	/* For a file that gives no title: its folders', unless its name gives
	 * another book, as the matcher takes them; the name's for one that gives
	 * only its series and its number. */
	if (title == NULL && dir_title != NULL && !(has_name && name_contradicts(&named, dir_author, dir_title))) {
		title = g_steal_pointer(&dir_title);
		if (author == NULL)
			author = g_strdup(dir_author);
	} else if (has_name && (title == NULL || only_place(said->title, &named))) {
		g_free(title);
		title = g_strdup(named.title);
		if (author == NULL)
			author = g_strdup(named.author);
	}
	/* (A name with no author, "scan 1", says less than an ISBN.) */
	if (said->title == NULL && said->isbn != NULL && (title == NULL || author == NULL))
		return g_strdup(said->isbn);
	if (title == NULL)
		return NULL;
	if (author == NULL)
		author = axis_books_name_author(said->path, title);
	if (author == NULL)
		author = g_strdup(dir_author);
	/* (The author is asked for with a long title too: it is the title that
	 * is cut, after a whole word.) */
	if (author != NULL) {
		g_autofree gchar *whole = axis_books_query_author(author);

		asked = axis_books_cut_text(whole, AXIS_META_QUERY_MAX_CHARS / 2);
	}
	room = AXIS_META_QUERY_MAX_CHARS - (asked != NULL ? g_utf8_strlen(asked, -1) + 1 : 0);
	if (g_utf8_strlen(title, -1) > room) {
		gchar *cut = axis_books_cut_text(title, room);
		gchar *space = strrchr(cut, ' ');

		if (space != NULL && space != cut)
			*space = '\0';
		g_free(title);
		title = cut;
	}
	return asked != NULL ? g_strdup_printf("%s %s", title, asked) : g_steal_pointer(&title);
}

gchar *
axis_books_title_key(const gchar *title)
{
	g_autofree gchar *whole = NULL;
	g_autofree gchar *subtitle = NULL;
	gchar *head = NULL;

	title_parts(title, FALSE, &whole, &head, &subtitle);
	return head;
}

gchar *
axis_books_subtitle_key(const gchar *title)
{
	g_autofree gchar *whole = NULL;
	g_autofree gchar *head = NULL;
	gchar *subtitle = NULL;

	title_parts(title, FALSE, &whole, &head, &subtitle);
	/* (A subtitle with no title before it is no subtitle.) */
	if (head == NULL)
		g_clear_pointer(&subtitle, g_free);
	return subtitle;
}

gchar *
axis_books_author_key(const gchar *authors)
{
	/* ("Example, Ann" is "Ann Example".) */
	g_autofree gchar *first = axis_books_first_author(authors);
	gchar *key = first != NULL ? axis_meta_book_words(first) : NULL;

	if (key != NULL && key[0] == '\0')
		g_clear_pointer(&key, g_free);
	return key;
}
