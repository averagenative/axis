/*
 * axis-books-match.c - which work a book file is, from what it says of
 * itself: the one matcher of the import folder, of identification and of
 * the Calibre library
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * (add-books-module, stage 3, design.md section 7.)  What a file says of
 * itself (its title, its authors, its first ISBN, and in a Calibre library
 * its other identifiers) and the names of the folders it is in are matched
 * to a work, in this order: an ISBN of an edition of the work (the store's,
 * else the provider's), when the work is the one the file says it is; then
 * another identifier the store knows; then its title and authors, which
 * only one work may fit, or one that has exactly its title and author; then
 * its folders' names, when they are the file's own.  The file's own name is
 * a witness of what it says, never a source of a title.  Built for the import folder (axis-books-import-folder.c), taken out
 * of it for identification and the Calibre library without a change of
 * rule ("Hold and ask": a clean candidate only, never a guess).
 */

#include "modules/books/axis-books-private.h"

#include <string.h>

#include "library/axis-library-name.h"
#include "meta/axis-meta-book.h"
#include "release/axis-release-book.h"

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

/* The key of @text (@length bytes, -1: all) without a leading article;
 * %NULL when it folds to nothing. */
static gchar *
part_key(
	const gchar *text,
	gssize       length
){
	static const gchar *const articles[] = { ", the", ", an", ", a" };
	g_autofree gchar *part = g_strchomp(length < 0 ? g_strdup(text) : g_strndup(text, (gsize)length));
	gsize n = strlen(part);
	gchar *key;
	guint i;

	/* "Quiet Orchard, The" is "Quiet Orchard". */
	for (i = 0; i < G_N_ELEMENTS(articles); i++) {
		gsize a = strlen(articles[i]);

		if (n > a && g_ascii_strcasecmp(part + n - a, articles[i]) == 0) {
			part[n - a] = '\0';
			break;
		}
	}
	key = axis_release_title_key(without_article(part));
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
 * each folded without a leading article. */
static void
title_parts(
	const gchar  *title,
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
	*whole = part_key(title, -1);
	if (colon == NULL || colon == title) {
		*head = g_strdup(*whole);
		return;
	}
	/* The part before the colon without the groups of a series at its end
	 * ("Grey (Saltmere Cycle, Book 3): Ashes"). */
	{
		g_autofree gchar *before = g_strndup(title, (gsize)(colon - title));
		g_autofree gchar *bare = without_series_tail(before);

		*head = part_key(bare, -1);
	}
	*subtitle = part_key(colon + 1, -1);
	/* A publisher's label ("A Novel") is no subtitle. */
	if (*subtitle != NULL && is_label(colon + 1))
		g_clear_pointer(subtitle, g_free);
}

gboolean
axis_books_title_fits(
	const gchar *title,
	const gchar *other
){
	g_autofree gchar *whole = NULL;
	g_autofree gchar *head = NULL;
	g_autofree gchar *subtitle = NULL;
	g_autofree gchar *other_whole = NULL;
	g_autofree gchar *other_head = NULL;
	g_autofree gchar *other_subtitle = NULL;

	title_parts(title, &whole, &head, &subtitle);
	title_parts(other, &other_whole, &other_head, &other_subtitle);
	/* The whole titles, folded, alike ("Saga Book One" is "Saga: Book
	 * One"). */
	if (whole != NULL && other_whole != NULL && strcmp(whole, other_whole) == 0)
		return TRUE;
	/* The same title before a subtitle: a subtitle missing on one side, or
	 * the same on both ("Saga (Saltmere Cycle, Book 1): Ashes"), fits; two
	 * different subtitles never do ("Saga: Book One" is not "Saga: Book
	 * Two"). */
	if (head == NULL || other_head == NULL || strcmp(head, other_head) != 0)
		return FALSE;
	return subtitle == NULL || other_subtitle == NULL || strcmp(subtitle, other_subtitle) == 0;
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
	const gchar *p;

	if (title == NULL || other == NULL)
		return FALSE;
	for (p = title; *p != '\0'; p++) {
		g_autofree gchar *rest = after_separator(title, p);
		g_autofree gchar *before = NULL;

		if (rest == NULL || is_label(rest) || only_volume(rest))
			continue;
		before = g_strndup(title, (gsize)(p - title));
		if (gathers(before))
			return FALSE;
		if (axis_books_title_fits(rest, other))
			return TRUE;
	}
	return FALSE;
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

		if (rest == NULL || is_label(rest) || only_volume(rest))
			continue;
		before = g_strndup(title, (gsize)(p - title));
		if (names_position(before) && !gathers(before))
			return g_steal_pointer(&rest);
	}
	return NULL;
}

/* Whether the work's title @work names another form of the book than the
 * file's title @title does: a comic, a radio play, a guide. */
static gboolean
other_form(
	const gchar *work,
	const gchar *title
){
	static const gchar *const forms[] = { "graphic novel", "dramatis", "dramatiz", "adaptation", "screenplay",
		"study guide", "bbc radio", "full-cast", "full cast" };
	g_autofree gchar *a = g_utf8_casefold(work, -1);
	g_autofree gchar *b = g_utf8_casefold(title, -1);
	guint i;

	for (i = 0; i < G_N_ELEMENTS(forms); i++) {
		if (strstr(a, forms[i]) != NULL && strstr(b, forms[i]) == NULL)
			return TRUE;
	}
	return FALSE;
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
		guint k;

		if (t->kind != AXIS_META_KIND_BOOK || t->title == NULL || !axis_books_title_fits(title, t->title))
			continue;
		if (!work_families(conn, t->id, t, families, error))
			return FALSE;
		if (families->len == 0 || !axis_books_names_family(families, author))
			continue;
		for (k = 0; k < fit->len; k++) {
			if (g_array_index(fit, gint64, k) == t->id)
				break;
		}
		if (k == fit->len)
			g_array_append_val(fit, t->id);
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
 * *@only_other: the only work of @fit is a comic, a play or a guide of the
 * book, which the file does not say it is.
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
	g_autofree gchar *whole = title != NULL ? part_key(title, -1) : NULL;
	g_autofree gchar *whole_bare = bare != NULL ? part_key(bare, -1) : NULL;
	g_autofree gchar *author_words = axis_books_name_words(author);
	gboolean managed = FALSE;
	guint exact = 0;
	guint i;

	*chosen = 0;
	*only_other = FALSE;
	for (i = 0; i < fit->len && !managed; i++) {
		g_autoptr(GPtrArray) families = g_ptr_array_new_with_free_func(g_free);
		g_autoptr(AxisDbResult) work = NULL;
		g_autoptr(AxisDbResult) credits = NULL;
		gint64 id = g_array_index(fit, gint64, i);
		g_autofree gchar *id_text = int_text(id);
		g_autofree gchar *cleaned = NULL;
		g_autofree gchar *key = NULL;
		const gchar *params[1];
		const gchar *subtitle;
		gboolean partial = FALSE;
		gboolean by = FALSE;
		gboolean has = FALSE;
		guint k;

		params[0] = id_text;
		if (!axis_db_conn_exec(conn, "SELECT t.title, t.subtitle, t.partial_book, EXISTS (SELECT 1 FROM book b"
		        " WHERE b.title_id = t.id) FROM meta_title t WHERE t.id = $1::bigint", 1, params, &work, error))
			return FALSE;
		if (axis_db_result_get_n_rows(work) != 1)
			continue;
		cleaned = axis_books_clean_title(axis_db_result_get_text(work, 0, 0), NULL);
		if (fit->len == 1 && title != NULL && other_form(cleaned, title))
			*only_other = TRUE;
		key = part_key(cleaned, -1);
		if (key == NULL || (g_strcmp0(key, whole) != 0 && g_strcmp0(key, whole_bare) != 0))
			continue;
		axis_db_result_get_boolean(work, 0, 2, &partial);
		axis_db_result_get_boolean(work, 0, 3, &has);
		subtitle = axis_db_result_get_text(work, 0, 1);
		/* (A subtitle that only notes the edition, "30th Anniversary
		 * Edition", tells no volume.) */
		if (partial || (subtitle != NULL && subtitle[0] != '\0' && only_volume(subtitle) && !edition_note(subtitle)))
			continue;
		if (!axis_db_conn_exec(conn, "SELECT a.name FROM meta_book_credit c JOIN meta_book_author a"
		        " ON a.id = c.author_id WHERE c.title_id = $1::bigint AND c.role = 'author' ORDER BY c.position"
		        " LIMIT 20", 1, params, &credits, error))
			return FALSE;
		for (k = 0; k < axis_db_result_get_n_rows(credits); k++) {
			const gchar *name = axis_db_result_get_text(credits, k, 0);
			g_autofree gchar *words = axis_books_name_words(name);

			axis_books_add_family(families, name);
			by = by || (words != NULL && g_strcmp0(words, author_words) == 0);
		}
		if (!by && (whole_name || !axis_books_names_family(families, author)))
			continue;
		exact++;
		if (*chosen == 0 || has)
			*chosen = id;
		managed = has && provider->most_read_first;
	}
	if (exact > 1 && !provider->most_read_first)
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

/* A search of @title and @author at @provider: the works that fit, added to
 * @fit.  *@answered: the provider answered (in time); *@partly (nullable):
 * its answer was read with books left out, and none of it fits, so that
 * "no book fits" cannot be told from it.  @problem: as note_problem(). */
static gboolean
search(
	AxisBooks                  *self,
	AxisDbConn                 *conn,
	const AxisMetaProviderInfo *provider,
	const gchar                *title,
	const gchar                *author,
	GArray                     *fit,
	gboolean                   *answered,
	gboolean                   *partly,
	gchar                     **problem,
	GError                    **error
){
	g_autofree gchar *asked = axis_books_query_author(author);
	g_autofree gchar *text = g_strdup_printf("%s %s", title, asked);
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
	ok = !*answered || fitting(conn, &answer, title, author, fit, error);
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
	gboolean                   *answered,
	gchar                     **problem,
	GError                    **error
){
	g_autofree gchar *bare = axis_books_bare_title(cleaned);
	gboolean partly = FALSE;
	gboolean again = FALSE;
	guint before = fit->len;

	if (!search(self, conn, provider, cleaned, author, fit, answered, &partly, problem, error))
		return FALSE;
	if (!*answered)
		return TRUE;
	if (fit->len == before && bare != NULL && strcmp(bare, cleaned) != 0) {
		if (!search(self, conn, provider, bare, author, fit, answered, &again, problem, error))
			return FALSE;
		if (!*answered)
			return TRUE;
	}
	if (fit->len == before && (partly || again))
		*answered = FALSE;
	return TRUE;
}

/* Whether the work @title_id (with @extra, nullable: the answer's work),
 * which an identifier the file gives names, is the one the file says it is:
 * its title fits the file's own title, or what one of the two holds after
 * its series ("Saltmere 7 - Grey", "Saltmere: Grey") fits the other; and,
 * when both name authors, a family name of the work's is a word of the
 * file's, or of the file's own name (an author misspelt inside the file).
 * A file that gives no title of its own has nothing to say against it. */
static gboolean
work_fits_file(
	AxisDbConn           *conn,
	gint64                title_id,
	const AxisMetaTitle  *extra,
	const AxisBooksSaid  *said,
	gboolean             *fits,
	GError              **error
){
	g_autoptr(GPtrArray) families = g_ptr_array_new_with_free_func(g_free);
	g_autoptr(AxisDbResult) stored = NULL;
	g_autofree gchar *title_text = int_text(title_id);
	g_autofree gchar *cleaned = axis_books_clean_title(said->title, said->authors);
	g_autofree gchar *bare = axis_books_bare_title(cleaned);
	const gchar *title = extra != NULL ? extra->title : NULL;
	const gchar *params[1];

	*fits = TRUE;
	if (said->title == NULL)
		return TRUE;
	if (title == NULL) {
		params[0] = title_text;
		if (!axis_db_conn_exec(conn, "SELECT title FROM meta_title WHERE id = $1::bigint", 1, params, &stored, error))
			return FALSE;
		title = axis_db_result_get_n_rows(stored) == 1 ? axis_db_result_get_text(stored, 0, 0) : NULL;
	}
	/* The file's title as it writes it, else without a note of its
	 * edition; the work's own title is never cut. */
	if (title == NULL || (!axis_books_title_fits(cleaned, title) && !axis_books_title_fits(bare, title) &&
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
 * is (work_fits_file()). */
static gboolean
by_isbn(
	AxisBooks                  *self,
	AxisDbConn                 *conn,
	const AxisMetaProviderInfo *provider,
	const AxisBooksSaid        *said,
	gint64                     *title_id,
	gboolean                   *fits,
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
	*answered = TRUE;
	if (!axis_meta_find_book_by_isbn(self->meta, said->isbn, title_id, error))
		return FALSE;
	if (*title_id > 0)
		return work_fits_file(conn, *title_id, NULL, said, fits, error);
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
		ok = work_fits_file(conn, *title_id, found, said, fits, error);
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
	if (!work_fits_file(conn, *title_id, NULL, said, &fits, error))
		return FALSE;
	if (!fits)
		*title_id = 0;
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
		const gchar *dash = strstr(parent, " - ");

		if (dash != NULL && dash != parent && dash[3] != '\0') {
			*author = g_strstrip(g_strndup(parent, (gsize)(dash - parent)));
			*title = g_strstrip(g_strdup(dash + 3));
		} else if (n >= 3) {
			*author = axis_library_name_display(parts[n - 3]);
			*title = g_strdup(parent);
		}
	}
	if (*author != NULL && (*author)[0] == '\0')
		g_clear_pointer(author, g_free);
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
	g_autofree gchar *work_key = NULL;
	const gchar *params[1];

	*alike = TRUE;
	params[0] = id;
	if (!axis_db_conn_exec(conn, "SELECT title FROM meta_title WHERE id = $1::bigint", 1, params, &work, error))
		return FALSE;
	if (axis_db_result_get_n_rows(work) != 1 || key == NULL)
		return TRUE;
	work_key = part_key(axis_db_result_get_text(work, 0, 0), -1);
	*alike = work_key == NULL || strncmp(work_key, key, MIN(strlen(key), 8)) == 0;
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
		if (!search_file(self, conn, provider, after, author, fit, answered, &unread, error))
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
	if (!search_file(self, conn, provider, swapped, name, fit, answered, &unread, error))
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
	gboolean answered = TRUE;
	gboolean by_folders;
	gboolean fits = FALSE;
	gboolean only_other = FALSE;
	gint64 isbn_work = 0;
	gint64 chosen = 0;
	guint k;

	*title_id = 0;
	*found = AXIS_BOOKS_FOUND_NONE;
	*how = AXIS_BOOKS_BY_NONE;
	if (said->use_folders)
		axis_books_folder_names(said->path, &dir_author, &dir_title);
	by_folders = folders_fit(said, dir_author, dir_title);
	/* A file that names no author ("Unknown"): the one its own name gives
	 * beside its title ("008 Grey - Ann Example.epub"). */
	if (author == NULL)
		author = axis_books_name_author(said->path, cleaned);
	/* 1. An ISBN the file gives, when its work is the one the file says. */
	if (said->isbn != NULL) {
		if (!by_isbn(self, conn, provider, said, &isbn_work, &fits, &answered, problem, error))
			return FALSE;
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
		} else if (said->title != NULL || by_folders) {
			*found = AXIS_BOOKS_FOUND_NO_ANSWER;
		}
		return TRUE;
	}
	/* 3. Its title and authors (the author its name or its folder gives when
	 * it names none: the title that has to fit is still the file's own). */
	if (author == NULL)
		author = g_strdup(dir_author);
	if (said->title != NULL) {
		if (author != NULL && !search_file(self, conn, provider, cleaned, author, fit, &answered, problem, error))
			return FALSE;
		if (answered && fit->len == 0 &&
		    !search_otherwise(self, conn, provider, said, cleaned, author, fit, &fit_title, &fit_author, &answered,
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
	/* 4. The folder's names, after the file's own words, when they are its. */
	if (fit->len == 0 && by_folders) {
		g_autofree gchar *dir_clean = axis_books_clean_title(dir_title, dir_author);

		if (!search_file(self, conn, provider, dir_clean, dir_author, fit, &answered, problem, error))
			return FALSE;
		if (!answered) {
			*found = AXIS_BOOKS_FOUND_NO_ANSWER;
			return TRUE;
		}
		if (fit->len > 0) {
			*how = said->title != NULL ? AXIS_BOOKS_BY_TITLE : AXIS_BOOKS_BY_FOLDERS;
			if (!settle(conn, provider, dir_clean, dir_author, FALSE, fit, &chosen, &only_other, error))
				return FALSE;
		}
	}
	/* An ISBN of another book than the file says.  Its work is the file's
	 * after all when it is the one that the title and the author, read
	 * otherwise, are.  Else the ISBN is another printing's or a mistake when
	 * one work has exactly the file's title and author, the file's own name
	 * says the same, and the ISBN's work does not start alike.  Otherwise a
	 * person chooses, the ISBN's work first among what fits. */
	if (isbn_work > 0) {
		const gchar *title = fit_title != NULL ? fit_title : cleaned;
		gboolean alike = TRUE;

		if (chosen > 0 && chosen != isbn_work &&
		    name_agrees(said->path, title, fit_author != NULL ? fit_author : author) &&
		    !starts_alike(conn, isbn_work, title, &alike, error))
			return FALSE;
		if (chosen > 0 && (chosen == isbn_work || !alike)) {
			*title_id = chosen;
			*found = AXIS_BOOKS_FOUND_ONE;
			*how = chosen == isbn_work ? AXIS_BOOKS_BY_ISBN : AXIS_BOOKS_BY_TITLE;
			return TRUE;
		}
		for (k = 0; k < fit->len && g_array_index(fit, gint64, k) != isbn_work; k++)
			;
		if (k < fit->len)
			g_array_remove_index(fit, k);
		g_array_prepend_val(fit, isbn_work);
		*found = AXIS_BOOKS_FOUND_ISBN_DIFFERS;
		*how = AXIS_BOOKS_BY_NONE;
		return TRUE;
	}
	if (chosen > 0 || (fit->len == 1 && !only_other)) {
		*title_id = chosen > 0 ? chosen : g_array_index(fit, gint64, 0);
		*found = AXIS_BOOKS_FOUND_ONE;
	} else if (fit->len > 0) {
		*found = AXIS_BOOKS_FOUND_SEVERAL;
	} else if (dir_author != NULL && dir_title != NULL && !by_folders) {
		/* Its folders name another book than it says it is: offered, never
		 * taken (a provider that does not answer now only offers nothing). */
		if (!search(self, conn, provider, dir_title, dir_author, fit, &answered, NULL, NULL, error))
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

gchar *
axis_books_title_key(const gchar *title)
{
	g_autofree gchar *whole = NULL;
	g_autofree gchar *subtitle = NULL;
	gchar *head = NULL;

	title_parts(title, &whole, &head, &subtitle);
	return head;
}

gchar *
axis_books_subtitle_key(const gchar *title)
{
	g_autofree gchar *whole = NULL;
	g_autofree gchar *head = NULL;
	gchar *subtitle = NULL;

	title_parts(title, &whole, &head, &subtitle);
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
