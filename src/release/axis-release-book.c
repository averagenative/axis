/*
 * axis-release-book.c - the reader of a book's release name
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * In order: the name is checked (at most AXIS_RELEASE_NAME_MAX bytes of
 * valid UTF-8 without a control character); a file's extension is taken off
 * (a book format's states it, an archive's or a container's does not); a
 * name without spaces is read as a scene name (Author-Title-MARKS-GROUP,
 * underscores or dots for spaces) or as a dotted name; what is in brackets
 * is read as marks (format, retail, year, language, audio, summary), as a
 * series ("(Saltmere Cycle #3)"), or kept as a part of its own when it is
 * one ("Author - [Series 03] - Title"), and is otherwise reported as not
 * understood; the marks at the end of the name are read off; the marks of
 * a pack, a summary, a study guide and an audio release are looked for in
 * the whole name; then the parts between " - " are the author, a series
 * with its number, and the title, or the name is "Title by Author", or a
 * title alone.  Each step is linear in the name.
 *
 * A hyphen without spaces about it is a character of a word ("The
 * Lantern-Bearers"), but for two that say themselves that they separate: those
 * about a series in brackets ("Ann Example-[Saltmere Cycle 03]-Ashes"), and one
 * that touches the author who is looked for, which only the caller knows
 * (axis_release_book_parse_for(): "Ann.Example-Ashes", "Ashes-Ann Example").
 */

#include "release/axis-release-book.h"
#include "release/axis-release.h"
#include "release/axis-release-private.h"

#include <string.h>

static const gchar *const format_names[AXIS_BOOK_N_FORMATS] = {
	"", "epub", "kepub", "azw3", "azw", "mobi", "pdf"
};

static const gchar *const format_labels[AXIS_BOOK_N_FORMATS] = {
	"no format stated", "EPUB", "KEPUB", "AZW3", "AZW", "MOBI", "PDF"
};

const gchar *
axis_book_format_name(AxisBookFormat format)
{
	return (guint)format < AXIS_BOOK_N_FORMATS ? format_names[format] : "";
}

const gchar *
axis_book_format_label(AxisBookFormat format)
{
	return (guint)format < AXIS_BOOK_N_FORMATS ? format_labels[format] : format_labels[0];
}

gboolean
axis_book_format_from_name(
	const gchar    *name,
	AxisBookFormat *format
){
	gint found = name != NULL ? axis_release_book_format_word(name, strlen(name)) : 0;

	if (found <= 0)
		return FALSE;
	if (format != NULL)
		*format = (AxisBookFormat)found;
	return TRUE;
}

void
axis_release_book_free(AxisReleaseBook *book)
{
	if (book == NULL)
		return;
	g_free(book->author);
	g_free(book->title);
	g_free(book->series);
	g_free(book->language);
	g_free(book->pack_words);
	g_clear_pointer(&book->unknown, g_ptr_array_unref);
	g_free(book);
}

/* ── The patterns ───────────────────────────────────────────────── */

typedef struct
{
	GRegex *pack;
	GRegex *summary_prefix;
	GRegex *study_prefix;
	GRegex *study;
	GRegex *audio;
	GRegex *series;
	GRegex *series_marked;
} Patterns;

static gpointer
patterns_new(gpointer unused)
{
	Patterns *p = g_new0(Patterns, 1);
	GRegexCompileFlags flags = G_REGEX_CASELESS | G_REGEX_OPTIMIZE;

	/* Several books: "Books 1-4", "Vol. 1 to 3", "#1-3", "Collected Works",
	 * "Complete Series", "Box Set", "Omnibus", "Collection". */
	p->pack = g_regex_new("(?:\\b(?:books?|bks?|vols?|volumes?|parts?)\\.?\\s*|#\\s*)\\d{1,3}\\s*(?:-|to|thru|through|&)"
		"\\s*\\d{1,3}\\b|\\b(?:collected|complete)\\s+(?:works|series|collection|novels|stories|books)\\b|"
		"\\bbox(?:ed)?\\s*set\\b|\\bomnibus\\b|\\bcollection\\b", flags, 0, NULL);
	p->summary_prefix = g_regex_new("^\\s*(?:an?\\s+)?(?:summary(?:\\s*(?:and|&)\\s*analysis)?|analysis|quicklet)"
		"\\s*(?:of|on|for|:|-)\\s+", flags, 0, NULL);
	p->study_prefix = g_regex_new("^\\s*(?:an?\\s+)?(?:study\\s+guide|workbook|sparknotes|cliffs\\s*notes|bookrags)"
		"\\s*(?:for|to|on|of|:|-)\\s+", flags, 0, NULL);
	p->study = g_regex_new("\\bstudy\\s+guide\\b|\\bworkbook\\b|\\bsparknotes\\b|\\bcliffs\\s*notes\\b", flags, 0,
		NULL);
	p->audio = g_regex_new("\\baudio\\s*books?\\b|\\bunabridged\\b|\\babridged\\b|\\bm4b\\b|\\bmp3\\b|"
		"\\bnarrated\\s+by\\b", flags, 0, NULL);
	/* A series and its number, as a part: "Saltmere Cycle 03", "Saltmere
	 * Cycle #3", "Saltmere Cycle, Book 3". */
	p->series = g_regex_new("^(.+?)[\\s,:]*(?:(?:book|bk|vol|volume|no|number)\\.?\\s*|#\\s*)?"
		"(?<!\\d)(\\d{1,3})$", flags, 0, NULL);
	/* The same in brackets after a title: only with "#" or "Book". */
	p->series_marked = g_regex_new("^(.+?)[\\s,:]*(?:(?:book|bk|vol|volume)\\.?\\s*|#\\s*)(?<!\\d)(\\d{1,3})$",
		flags, 0, NULL);
	return p;
}

static const Patterns *
patterns(void)
{
	static GOnce once = G_ONCE_INIT;

	return g_once(&once, patterns_new, NULL);
}

/* ── Small pieces ───────────────────────────────────────────────── */

/* @text with runs of spaces made one, without spaces or the separators
 * " -,:;" at either end; %NULL when nothing is left. */
static gchar *
tidy(
	const gchar *text,
	gsize        length
){
	GString *out = g_string_sized_new(length + 1);
	gboolean space = FALSE;
	gsize i;

	for (i = 0; i < length; i++) {
		gchar c = text[i];

		if (c == ' ' || c == '\t') {
			space = out->len > 0;
			continue;
		}
		if (space)
			g_string_append_c(out, ' ');
		space = FALSE;
		g_string_append_c(out, c);
	}
	while (out->len > 0 && strchr(" -,:;", out->str[out->len - 1]) != NULL)
		g_string_truncate(out, out->len - 1);
	while (out->len > 0 && strchr(" -,:;", out->str[0]) != NULL)
		g_string_erase(out, 0, 1);
	if (out->len == 0) {
		g_string_free(out, TRUE);
		return NULL;
	}
	return g_string_free(out, FALSE);
}

static void
add_format(
	AxisReleaseBook *book,
	gint             format
){
	if (format <= 0 || format >= AXIS_BOOK_N_FORMATS)
		return;
	if (book->format == AXIS_BOOK_FORMAT_NONE)
		book->format = (AxisBookFormat)format;
	book->formats |= AXIS_BOOK_FORMAT_BIT(format);
}

static gboolean
is_year(
	const gchar *word,
	gsize        length
){
	gint value;

	if (length != 4 || !g_ascii_isdigit(word[0]) || !g_ascii_isdigit(word[1]) || !g_ascii_isdigit(word[2]) ||
	    !g_ascii_isdigit(word[3]))
		return FALSE;
	value = (word[0] - '0') * 1000 + (word[1] - '0') * 100 + (word[2] - '0') * 10 + (word[3] - '0');
	return value >= 1450 && value <= 2100;
}

static gboolean
word_is(
	const gchar *word,
	gsize        length,
	const gchar *what
){
	return strlen(what) == length && g_ascii_strncasecmp(word, what, length) == 0;
}

/*
 * Whether one word is a mark of a book's name, and if so, applies it when
 * @apply: a format, "retail", a year, a language (two-letter codes only
 * @in_brackets), an audio word, and in brackets "summary", "workbook" and
 * the words that say only that it is a book ("ebook").
 */
static gboolean
mark_word(
	AxisReleaseBook *book,
	const gchar     *word,
	gsize            length,
	gboolean         in_brackets,
	gboolean         apply
){
	gint format = axis_release_book_format_word(word, length);
	const gchar *language;
	gsize i;

	if (length == 0)
		return TRUE;
	if (format > 0) {
		if (apply)
			add_format(book, format);
		return TRUE;
	}
	if (word_is(word, length, "retail")) {
		if (apply)
			book->retail = TRUE;
		return TRUE;
	}
	if (is_year(word, length)) {
		if (apply && book->year == 0)
			book->year = (gint)g_ascii_strtoll(word, NULL, 10);
		return TRUE;
	}
	language = axis_release_book_language_word(word, length, in_brackets);
	/* Outside brackets only in capitals ("ENG", "GERMAN"): "Dan" and "Chi"
	 * end titles. */
	for (i = 0; language != NULL && !in_brackets && i < length; i++) {
		if (g_ascii_islower(word[i]))
			language = NULL;
	}
	if (language != NULL) {
		if (apply && book->language == NULL)
			book->language = g_strdup(language);
		return TRUE;
	}
	if (word_is(word, length, "audiobook") || word_is(word, length, "audiobooks") ||
	    word_is(word, length, "unabridged") || word_is(word, length, "abridged") || word_is(word, length, "m4b") ||
	    word_is(word, length, "mp3") || word_is(word, length, "m4a") || word_is(word, length, "aac") ||
	    word_is(word, length, "flac") || (in_brackets && word_is(word, length, "audio"))) {
		if (apply)
			book->audio = TRUE;
		return TRUE;
	}
	if (!in_brackets)
		return FALSE;
	if (word_is(word, length, "summary")) {
		if (apply)
			book->summary = TRUE;
		return TRUE;
	}
	if (word_is(word, length, "workbook") || word_is(word, length, "sparknotes") ||
	    word_is(word, length, "cliffsnotes")) {
		if (apply)
			book->study_guide = TRUE;
		return TRUE;
	}
	return word_is(word, length, "ebook") || word_is(word, length, "e-book") || word_is(word, length, "ebooks");
}

/* Whether every word of @text (split at spaces and " /,;|+&_") is a mark;
 * applied when @apply. */
static gboolean
all_marks(
	AxisReleaseBook *book,
	const gchar     *text,
	gsize            length,
	gboolean         apply
){
	gsize i = 0;
	gboolean any = FALSE;

	while (i < length) {
		gsize start;

		while (i < length && strchr(" /,;|+&_.", text[i]) != NULL)
			i++;
		start = i;
		while (i < length && strchr(" /,;|+&_.", text[i]) == NULL)
			i++;
		if (i == start)
			continue;
		if (!mark_word(book, text + start, i - start, TRUE, apply))
			return FALSE;
		any = TRUE;
	}
	return any;
}

/* A series and its number read from @text by @regex: %TRUE with *@name
 * (nullable: a bare "Book 3") and *@number. */
static gboolean
read_series(
	GRegex       *regex,
	const gchar  *text,
	gchar       **name,
	gint         *number
){
	g_autoptr(GMatchInfo) match = NULL;
	g_autofree gchar *head = NULL;
	g_autofree gchar *digits = NULL;
	g_autofree gchar *lower = NULL;

	*name = NULL;
	*number = -1;
	if (text == NULL || !g_regex_match(regex, text, 0, &match))
		return FALSE;
	head = g_match_info_fetch(match, 1);
	digits = g_match_info_fetch(match, 2);
	*name = tidy(head, strlen(head));
	*number = (gint)g_ascii_strtoll(digits, NULL, 10);
	lower = *name != NULL ? g_ascii_strdown(*name, -1) : NULL;
	/* "Book 3" alone names no series; a year is no number in a series. */
	if (lower != NULL && (strcmp(lower, "book") == 0 || strcmp(lower, "bk") == 0 || strcmp(lower, "vol") == 0 ||
	    strcmp(lower, "volume") == 0 || strcmp(lower, "no") == 0 || strcmp(lower, "number") == 0 ||
	    strcmp(lower, "#") == 0))
		g_clear_pointer(name, g_free);
	return TRUE;
}

/* ── Steps ──────────────────────────────────────────────────────── */

/* Takes a file's extension off @text (in place): a book format's is read as
 * the format stated ("kepub.epub" as KEPUB), an archive's or a container's
 * is dropped. */
static void
strip_extension(
	AxisReleaseBook *book,
	GString         *text
){
	static const gchar *const dropped[] = { "rar", "zip", "7z", "nzb", "torrent", "tar", "gz", NULL };
	guint round;

	for (round = 0; round < 2; round++) {
		const gchar *dot = strrchr(text->str, '.');
		gsize length;
		gint format;
		guint i;
		gboolean drop = FALSE;

		if (dot == NULL || dot == text->str)
			return;
		length = text->len - (gsize)(dot + 1 - text->str);
		if (length == 0 || length > 7 || strchr(dot + 1, ' ') != NULL)
			return;
		format = axis_release_book_format_word(dot + 1, length);
		for (i = 0; dropped[i] != NULL && format == 0; i++)
			drop = drop || word_is(dot + 1, length, dropped[i]);
		if (format == 0 && !drop)
			return;
		/* "x.kepub.epub": the KEPUB is the format, the EPUB its container. */
		if (format == AXIS_BOOK_FORMAT_EPUB && dot - text->str > 6 &&
		    g_ascii_strncasecmp(dot - 6, ".kepub", 6) == 0) {
			g_string_truncate(text, (gsize)(dot - text->str));
			continue;
		}
		if (format > 0)
			add_format(book, format);
		g_string_truncate(text, (gsize)(dot - text->str));
		if (format > 0)
			return;
	}
}

/*
 * A name without spaces.  A scene name, fields between hyphens with
 * underscores or dots for spaces, whose fields after the first two include
 * a mark ("Ann_Example-The_Saltmere_Ledger-RETAIL-EPUB-2021-GRP"): its
 * author, title and marks are set, its last field not understood is the
 * group (dropped), and %TRUE.  Otherwise the dots and underscores become
 * spaces in @text, and %FALSE.
 */
static gboolean
read_spaceless(
	AxisReleaseBook *book,
	GString         *text
){
	g_auto(GStrv) fields = NULL;
	guint n;
	guint i;
	gboolean marked = FALSE;

	if (strchr(text->str, ' ') != NULL)
		return FALSE;
	fields = g_strsplit(text->str, "-", 64);
	n = g_strv_length(fields);
	for (i = 2; i < n && !marked; i++)
		marked = fields[i][0] != '\0' && mark_word(book, fields[i], strlen(fields[i]), FALSE, FALSE);
	if (n >= 3 && marked) {
		for (i = 0; i < n; i++)
			g_strdelimit(fields[i], "._", ' ');
		book->author = tidy(fields[0], strlen(fields[0]));
		book->title = tidy(fields[1], strlen(fields[1]));
		for (i = 2; i < n; i++) {
			gchar *words;

			if (mark_word(book, fields[i], strlen(fields[i]), FALSE, TRUE))
				continue;
			if (i + 1 == n)
				continue;
			words = tidy(fields[i], strlen(fields[i]));
			if (words != NULL && book->unknown->len < 16)
				g_ptr_array_add(book->unknown, words);
			else
				g_free(words);
		}
		return TRUE;
	}
	g_strdelimit(text->str, "._", ' ');
	return FALSE;
}

/* Whether the text before @at, without spaces at its end, is empty or ends
 * in a hyphen, and the text after @end, without spaces at its start, is
 * empty or starts with one: the group is a part of its own. */
static gboolean
whole_part(
	const GString *text,
	gsize          at,
	gsize          end
){
	gsize b = at;
	gsize a = end;

	while (b > 0 && text->str[b - 1] == ' ')
		b--;
	while (a < text->len && text->str[a] == ' ')
		a++;
	return (b == 0 || text->str[b - 1] == '-') && (a == text->len || text->str[a] == '-');
}

/* Puts spaces about the hyphen at @at of @text, where it has none: the
 * number of characters added before and with it. */
static gsize
space_hyphen(
	GString *text,
	gsize    at
){
	gsize added = 0;

	if (at > 0 && text->str[at - 1] != ' ') {
		g_string_insert_c(text, (gssize)at, ' ');
		added++;
	}
	if (at + added + 1 < text->len && text->str[at + added + 1] != ' ')
		g_string_insert_c(text, (gssize)(at + added + 1), ' ');
	return added;
}

/* What is in brackets: read, and taken out of @text (a part of its own
 * stays, without its brackets). */
static void
read_brackets(
	AxisReleaseBook *book,
	GString         *text
){
	const Patterns *p = patterns();
	gboolean spaced = FALSE;
	gsize i = 0;

	while (i < text->len) {
		gchar open = text->str[i];
		gchar close = open == '(' ? ')' : open == '[' ? ']' : open == '{' ? '}' : '\0';
		const gchar *end;
		gsize length;
		g_autofree gchar *content = NULL;
		gchar *name = NULL;
		gint number = -1;

		if (close == '\0') {
			i++;
			continue;
		}
		end = memchr(text->str + i + 1, close, text->len - i - 1);
		if (end == NULL) {
			/* An open bracket that never closes is a character of the name. */
			i++;
			continue;
		}
		length = (gsize)(end - (text->str + i + 1));
		content = g_strndup(text->str + i + 1, length);
		if (all_marks(book, content, length, FALSE)) {
			all_marks(book, content, length, TRUE);
		} else if (whole_part(text, i, (gsize)(end - text->str) + 1)) {
			/* "Author - [Saltmere Cycle 03] - Title": a part. */
			gsize before = text->len;

			g_string_erase(text, i + length + 1, 1);
			g_string_erase(text, i, 1);
			/* A series between hyphens without spaces: they separate it.  (A
			 * name has one.) */
			if (!spaced && read_series(p->series, content, &name, &number)) {
				spaced = TRUE;
				if (i + length < text->len && text->str[i + length] == '-')
					space_hyphen(text, i + length);
				if (i > 0 && text->str[i - 1] == '-')
					space_hyphen(text, i - 1);
			}
			g_clear_pointer(&name, g_free);
			i += length + (text->len + 2 - before);
			i = MIN(i, text->len);
			continue;
		} else if (g_regex_match(p->pack, content, 0, NULL) || g_regex_match(p->study, content, 0, NULL) ||
		           g_regex_match(p->audio, content, 0, NULL)) {
			/* Read by the whole name's marks, after. */
			i = (gsize)(end - text->str) + 1;
			continue;
		} else if (book->series == NULL && read_series(p->series_marked, content, &name, &number) && name != NULL) {
			book->series = name;
			book->series_number = number;
		} else {
			g_autofree gchar *words = tidy(content, length);

			g_free(name);
			if (words != NULL && book->unknown->len < 16)
				g_ptr_array_add(book->unknown, g_steal_pointer(&words));
		}
		g_string_erase(text, i, length + 2);
		g_string_insert_c(text, i, ' ');
		i++;
	}
}

/* The marks at the end of @text, read off (never all of it). */
static void
read_trailing(
	AxisReleaseBook *book,
	GString         *text
){
	for (;;) {
		gsize end = text->len;
		gsize start;

		while (end > 0 && (text->str[end - 1] == ' ' || text->str[end - 1] == '-'))
			end--;
		start = end;
		while (start > 0 && text->str[start - 1] != ' ' && text->str[start - 1] != '-')
			start--;
		if (start == 0 || start == end || !mark_word(book, text->str + start, end - start, FALSE, FALSE))
			return;
		/* A year is read off only when a title stays before it. */
		mark_word(book, text->str + start, end - start, FALSE, TRUE);
		g_string_truncate(text, start);
	}
}

/* The marks of a pack, a summary, a study guide and an audio release,
 * anywhere in the name; a summary's or a study guide's opening words are
 * taken off @text. */
static void
read_whole_marks(
	AxisReleaseBook *book,
	GString         *text,
	const gchar     *name
){
	const Patterns *p = patterns();
	g_autoptr(GMatchInfo) match = NULL;
	gint start = 0;
	gint end = 0;

	if (g_regex_match(p->pack, name, 0, &match) && g_match_info_fetch_pos(match, 0, &start, &end)) {
		book->pack = TRUE;
		book->pack_words = g_strndup(name + start, (gsize)(end - start));
	}
	if (g_regex_match(p->audio, name, 0, NULL))
		book->audio = TRUE;
	if (g_regex_match(p->study, name, 0, NULL))
		book->study_guide = TRUE;
	g_clear_pointer(&match, g_match_info_unref);
	if (g_regex_match(p->summary_prefix, text->str, 0, &match) && g_match_info_fetch_pos(match, 0, &start, &end)) {
		book->summary = TRUE;
		g_string_erase(text, 0, end);
	}
	g_clear_pointer(&match, g_match_info_unref);
	if (g_regex_match(p->study_prefix, text->str, 0, &match) && g_match_info_fetch_pos(match, 0, &start, &end)) {
		book->study_guide = TRUE;
		g_string_erase(text, 0, end);
	}
}

/* The parts between " - " (or a dash with spaces about it). */
static GPtrArray *
split_parts(const gchar *text)
{
	GPtrArray *parts = g_ptr_array_new_with_free_func(g_free);
	const gchar *start = text;
	const gchar *at = text;

	while (*at != '\0') {
		gsize sep = 0;

		if (at[0] == ' ' && at[1] == '-' && at[2] == ' ')
			sep = 3;
		else if (at[0] == ' ' && (guchar)at[1] == 0xe2 && (guchar)at[2] == 0x80 &&
		         ((guchar)at[3] == 0x93 || (guchar)at[3] == 0x94) && at[4] == ' ')
			sep = 5;
		if (sep == 0) {
			at++;
			continue;
		}
		{
			gchar *part = tidy(start, (gsize)(at - start));

			if (part != NULL)
				g_ptr_array_add(parts, part);
		}
		at += sep;
		start = at;
	}
	{
		gchar *part = tidy(start, strlen(start));

		if (part != NULL)
			g_ptr_array_add(parts, part);
	}
	return parts;
}

/* "Title by Author": split at the last " by ". */
static gboolean
read_by(
	AxisReleaseBook *book,
	const gchar     *text
){
	const gchar *found = NULL;
	const gchar *at;

	for (at = text; *at != '\0'; at++) {
		if (at[0] == ' ' && g_ascii_strncasecmp(at + 1, "by ", 3) == 0)
			found = at;
	}
	if (found == NULL || found == text)
		return FALSE;
	book->title = tidy(text, (gsize)(found - text));
	book->author = tidy(found + 4, strlen(found + 4));
	if (book->title == NULL || book->author == NULL) {
		g_clear_pointer(&book->title, g_free);
		g_clear_pointer(&book->author, g_free);
		return FALSE;
	}
	return TRUE;
}

static gchar *
join_parts(
	GPtrArray *parts,
	guint      from
){
	GString *out = g_string_new(NULL);
	guint i;

	for (i = from; i < parts->len; i++)
		g_string_append_printf(out, "%s%s", i > from ? " - " : "", (const gchar *)g_ptr_array_index(parts, i));
	return g_string_free(out, out->len == 0);
}

static void
read_parts(
	AxisReleaseBook *book,
	const gchar     *text
){
	const Patterns *p = patterns();
	g_autoptr(GPtrArray) parts = split_parts(text);
	gchar *name = NULL;
	gint number = -1;

	if (parts->len == 0)
		return;
	if (parts->len == 1) {
		if (!read_by(book, g_ptr_array_index(parts, 0)))
			book->title = g_strdup(g_ptr_array_index(parts, 0));
		return;
	}
	if (parts->len == 2) {
		const gchar *second = g_ptr_array_index(parts, 1);

		/* "Title - by Author". */
		if (g_ascii_strncasecmp(second, "by ", 3) == 0 && second[3] != '\0') {
			book->title = g_strdup(g_ptr_array_index(parts, 0));
			book->author = tidy(second + 3, strlen(second + 3));
			return;
		}
		book->author = g_strdup(g_ptr_array_index(parts, 0));
		book->title = g_strdup(second);
		book->either_order = TRUE;
		return;
	}
	book->author = g_strdup(g_ptr_array_index(parts, 0));
	if (!book->pack && book->series == NULL && read_series(p->series, g_ptr_array_index(parts, 1), &name, &number)) {
		book->series = name;
		book->series_number = number;
		book->title = join_parts(parts, 2);
		return;
	}
	g_free(name);
	book->title = join_parts(parts, 1);
}

/* A hyphen without spaces that touches @author, at the start of @text or at the
 * end of a part of it, separates: spaces are put about it.  @author is compared
 * as it is and without its dots ("T. R. Example"), whatever the case. */
static void
space_author(
	GString     *text,
	const gchar *author
){
	g_autoptr(GString) plain = g_string_new(NULL);
	const gchar *forms[2];
	const gchar *p;
	guint i;

	for (p = author; *p != '\0'; p++) {
		if (*p != '.')
			g_string_append_c(plain, *p);
	}
	forms[0] = author;
	forms[1] = plain->str;
	for (i = 0; i < G_N_ELEMENTS(forms); i++) {
		gsize length = strlen(forms[i]);
		gsize at;

		if (length < 3 || length >= text->len)
			continue;
		if (g_ascii_strncasecmp(text->str, forms[i], length) == 0 && text->str[length] == '-' &&
		    text->str[length + 1] != ' ' && text->str[length + 1] != '\0') {
			space_hyphen(text, length);
			return;
		}
		for (at = 2; at + length <= text->len; at++) {
			if (text->str[at - 1] != '-' || text->str[at - 2] == ' ' ||
			    g_ascii_strncasecmp(text->str + at, forms[i], length) != 0 ||
			    (text->str[at + length] != '\0' && strchr(" [({-", text->str[at + length]) == NULL))
				continue;
			space_hyphen(text, at - 1);
			return;
		}
	}
}

/* ── Reading ────────────────────────────────────────────────────── */

AxisReleaseBook *
axis_release_book_parse(const gchar *name)
{
	return axis_release_book_parse_for(name, NULL);
}

AxisReleaseBook *
axis_release_book_parse_for(
	const gchar *name,
	const gchar *author
){
	AxisReleaseBook *book = g_new0(AxisReleaseBook, 1);
	g_autoptr(GString) text = NULL;
	const gchar *at;
	gsize length;

	book->series_number = -1;
	book->unknown = g_ptr_array_new_with_free_func(g_free);
	if (name == NULL || *name == '\0') {
		book->refused = "there is no name";
		return book;
	}
	length = strlen(name);
	if (length > AXIS_RELEASE_NAME_MAX) {
		book->refused = "it is longer than 512 bytes";
		return book;
	}
	if (!g_utf8_validate(name, (gssize)length, NULL)) {
		book->refused = "it is not text";
		return book;
	}
	for (at = name; *at != '\0'; at = g_utf8_next_char(at)) {
		if (g_unichar_iscntrl(g_utf8_get_char(at))) {
			book->refused = "it is not text";
			return book;
		}
	}
	text = g_string_new(name);
	strip_extension(book, text);
	if (read_spaceless(book, text)) {
		read_whole_marks(book, text, name);
		return book;
	}
	if (author != NULL)
		space_author(text, author);
	read_brackets(book, text);
	read_trailing(book, text);
	read_whole_marks(book, text, name);
	read_parts(book, text->str);
	return book;
}

const gchar *
axis_release_book_language(const gchar *word)
{
	return word != NULL ? axis_release_book_language_word(word, strlen(word), TRUE) : NULL;
}

gchar *
axis_release_book_describe(const AxisReleaseBook *book)
{
	GString *out = g_string_new(NULL);
	guint i;

	if (book->refused != NULL) {
		g_string_append_printf(out, "refused: %s", book->refused);
		return g_string_free(out, FALSE);
	}
	if (book->author != NULL)
		g_string_append_printf(out, "author='%s' ", book->author);
	else
		g_string_append(out, "no-author-part ");
	if (book->title != NULL)
		g_string_append_printf(out, "title='%s' ", book->title);
	if (book->series != NULL || book->series_number >= 0)
		g_string_append_printf(out, "series='%s' number=%d ", book->series != NULL ? book->series : "",
			book->series_number);
	if (book->year > 0)
		g_string_append_printf(out, "year=%d ", book->year);
	for (i = 1; i < AXIS_BOOK_N_FORMATS; i++) {
		if ((book->formats & AXIS_BOOK_FORMAT_BIT(i)) != 0)
			g_string_append_printf(out, "%s%s ", i == (guint)book->format ? "format=" : "also=", format_names[i]);
	}
	if (book->language != NULL)
		g_string_append_printf(out, "language=%s ", book->language);
	if (book->retail)
		g_string_append(out, "retail ");
	if (book->pack)
		g_string_append_printf(out, "pack='%s' ", book->pack_words != NULL ? book->pack_words : "");
	if (book->summary)
		g_string_append(out, "summary ");
	if (book->study_guide)
		g_string_append(out, "study-guide ");
	if (book->audio)
		g_string_append(out, "audio ");
	if (book->either_order)
		g_string_append(out, "either-order ");
	for (i = 0; i < book->unknown->len; i++)
		g_string_append_printf(out, "unknown='%s' ", (const gchar *)g_ptr_array_index(book->unknown, i));
	if (out->len > 0 && out->str[out->len - 1] == ' ')
		g_string_truncate(out, out->len - 1);
	return g_string_free(out, FALSE);
}
