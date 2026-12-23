/*
 * axis-books-irc-words.c - the question for an IRC search bot, and what a
 * bot's words mean (see axis-books-irc-words.h)
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */

#include "modules/books/axis-books-irc-words.h"

#include <string.h>

/* ── The question ───────────────────────────────────────────────── */

static gboolean
is_apostrophe(gunichar c)
{
	return c == '\'' || c == 0x2019 || c == 0x02bc;
}

static gboolean
is_letter(gunichar c)
{
	return g_unichar_isalnum(c) || g_unichar_ismark(c);
}

/* The words of @text, up to its first colon with @head: letters and digits,
 * and an apostrophe between two of them. */
static GPtrArray *
words_of(
	const gchar *text,
	gboolean     head
){
	GPtrArray *words = g_ptr_array_new_with_free_func(g_free);
	g_autofree gchar *valid = g_utf8_make_valid(text != NULL ? text : "", -1);
	g_autofree gchar *composed = g_utf8_normalize(valid, -1, G_NORMALIZE_DEFAULT_COMPOSE);
	GString *word = g_string_new(NULL);
	const gchar *p;

	for (p = composed != NULL ? composed : ""; ; p = g_utf8_next_char(p)) {
		gunichar c = g_utf8_get_char(p);

		if (is_letter(c)) {
			g_string_append_unichar(word, c);
		} else if (is_apostrophe(c) && word->len > 0 && is_letter(g_utf8_get_char(g_utf8_next_char(p)))) {
			g_string_append_c(word, '\'');
		} else if (word->len > 0) {
			g_ptr_array_add(words, g_strdup(word->str));
			g_string_truncate(word, 0);
		}
		if (c == 0 || (head && c == ':' && words->len > 0))
			break;
	}
	g_string_free(word, TRUE);
	return words;
}

gchar *
axis_books_irc_question_new(
	const gchar *title,
	const gchar *family
){
	g_autoptr(GPtrArray) words = words_of(title, TRUE);
	g_autoptr(GPtrArray) names = words_of(family, FALSE);
	g_autoptr(GString) question = g_string_new(NULL);
	g_autoptr(GString) name = g_string_new(NULL);
	g_autofree gchar *key = NULL;
	guint i;

	if (words->len == 0 || (names->len == 0 && words->len < 2))
		return NULL;
	for (i = 0; i < names->len; i++)
		g_string_append_printf(name, " %s", (const gchar *)g_ptr_array_index(names, i));
	if (name->len + 1 > AXIS_BOOKS_IRC_QUESTION_MAX_BYTES)
		return NULL;
	for (i = 0; i < words->len; i++) {
		const gchar *word = g_ptr_array_index(words, i);

		if (question->len + (i > 0 ? 1 : 0) + strlen(word) + name->len > AXIS_BOOKS_IRC_QUESTION_MAX_BYTES)
			break;
		g_string_append_printf(question, "%s%s", i > 0 ? " " : "", word);
	}
	/* (A first word that does not fit is no title to ask for.) */
	if (question->len == 0)
		return NULL;
	g_string_append(question, name->str);
	key = axis_books_irc_key(question->str, -1);
	if (strlen(key) < AXIS_BOOKS_IRC_KEY_MIN)
		return NULL;
	return g_string_free(g_steal_pointer(&question), FALSE);
}

/* ── What a bot says ────────────────────────────────────────────── */

/* The quotation marks that a text is found between.  A single one opens only
 * at a word's start and closes only at one's end, since it is an apostrophe
 * too. */
static const struct
{
	const gchar *open;
	const gchar *close;
} quotes[] = {
	{ "\"", "\"" },
	{ "\xe2\x80\x9c", "\xe2\x80\x9d" },
	{ "\xe2\x80\x9e", "\xe2\x80\x9c" },
	{ "\xc2\xab", "\xc2\xbb" },
	{ "'", "'" }
};

/* The end of the quotation that begins at @p, behind its mark: its text is
 * from *@inner to *@close.  %NULL when none begins there. */
static const gchar *
quotation(
	const gchar  *text,
	const gchar  *p,
	const gchar **inner,
	const gchar **close
){
	guint i;

	for (i = 0; i < G_N_ELEMENTS(quotes); i++) {
		gsize open = strlen(quotes[i].open);
		gsize shut = strlen(quotes[i].close);
		gboolean single = quotes[i].open[0] == '\'';
		const gchar *end;

		if (strncmp(p, quotes[i].open, open) != 0 || (single && p > text && g_ascii_isalnum(p[-1])))
			continue;
		end = strstr(p + open, quotes[i].close);
		while (single && end != NULL && g_ascii_isalnum(end[1]))
			end = strstr(end + 1, quotes[i].close);
		if (end == NULL)
			continue;
		*inner = p + open;
		*close = end;
		return end + shut;
	}
	return NULL;
}

/* @text without the last run of it whose letters and digits are @key, which
 * begins and ends with a word: *@found whether there was one.  Only one goes: a
 * bot says "Sorry" of its own beside a file that is named so. */
static gchar *
without_run(
	const gchar *text,
	const gchar *key,
	gboolean    *found
){
	gsize n = strlen(key);
	const gchar *start = NULL;
	const gchar *end = NULL;
	const gchar *p;

	for (p = text; n > 0 && *p != '\0'; p++) {
		const gchar *q = p;
		gsize have = 0;

		if (!g_ascii_isalnum(*p) || (p > text && g_ascii_isalnum(p[-1])))
			continue;
		for (; *q != '\0' && have < n; q++) {
			if (!g_ascii_isalnum(*q))
				continue;
			if (g_ascii_tolower(*q) != key[have])
				break;
			have++;
		}
		if (have == n && !g_ascii_isalnum(*q)) {
			start = p;
			end = q;
		}
	}
	if (start == NULL)
		return g_strdup(text);
	*found = TRUE;
	return g_strdup_printf("%.*s %s", (gint)(start - text), text, end);
}

/* Whether @word, or two words with a space between, is in @text by itself.  One
 * that ends in "*" may go on ("no match", "no matches", "no matching file"). */
static gboolean
has_word(
	const gchar *text,
	const gchar *word
){
	gboolean on = g_str_has_suffix(word, "*");
	g_autofree gchar *bare = g_strndup(word, strlen(word) - (on ? 1 : 0));
	gsize n = strlen(bare);
	const gchar *p = text;

	while ((p = strstr(p, bare)) != NULL) {
		if ((p == text || !g_ascii_isalnum(p[-1])) && (on || !g_ascii_isalnum(p[n])))
			return TRUE;
		p++;
	}
	return FALSE;
}

/* @text in small letters, with one space for each run of white space. */
static gchar *
folded(const gchar *text)
{
	g_autofree gchar *lower = g_ascii_strdown(text, -1);
	GString *out = g_string_new(NULL);
	const gchar *p;

	for (p = lower; *p != '\0'; p++) {
		if (*p != ' ')
			g_string_append_c(out, *p);
		else if (out->len > 0 && out->str[out->len - 1] != ' ')
			g_string_append_c(out, ' ');
	}
	return g_string_free(out, FALSE);
}

/* Whether the bot says @word of its own.  @asked: what was asked for, which it
 * may repeat; @taken: it was found in the notice and is not in @left. */
static gboolean
says(
	const gchar *left,
	const gchar *word,
	const gchar *asked,
	gboolean     taken
){
	return has_word(left, word) && (taken || !has_word(asked, word));
}

AxisBooksIrcSaid
axis_books_irc_said_of_search(
	const gchar *text,
	const gchar *search_bot,
	const gchar *question
){
	g_autofree gchar *key = axis_books_irc_key(question, -1);
	g_autofree gchar *bot = axis_books_irc_key(search_bot, -1);
	g_autofree gchar *with_bot = g_strconcat(bot, key, NULL);
	g_autofree gchar *asked = folded(question);
	g_autofree gchar *said = NULL;
	g_autofree gchar *left = NULL;
	g_autoptr(GString) outside = g_string_new(NULL);
	gboolean taken = FALSE;
	gboolean other = FALSE;
	const gchar *p = text;

	/* What it quotes: the question in hand is taken out, and another one says
	 * whom the notice is about. */
	while (*p != '\0') {
		const gchar *inner = NULL;
		const gchar *close = NULL;
		const gchar *end = quotation(text, p, &inner, &close);
		g_autofree gchar *quoted = end != NULL ? axis_books_irc_key(inner, (gssize)(close - inner)) : NULL;

		if (quoted == NULL || strlen(quoted) < AXIS_BOOKS_IRC_KEY_MIN) {
			g_string_append_c(outside, *p++);
			continue;
		}
		if (strcmp(quoted, key) == 0 || strcmp(quoted, with_bot) == 0)
			taken = TRUE;
		else
			other = TRUE;
		g_string_append_c(outside, ' ');
		p = end;
	}
	/* (What is quoted decides, whatever else of the notice is like the
	 * question.) */
	if (other && !taken)
		return AXIS_BOOKS_IRC_SAID_OTHER;
	/* Or without quotation marks. */
	left = taken ? g_strdup(outside->str) : without_run(outside->str, with_bot, &taken);
	if (!taken) {
		g_free(left);
		left = without_run(outside->str, key, &taken);
	}
	said = folded(left);
	if (says(said, "denied", asked, taken) || says(said, "too many", asked, taken))
		return AXIS_BOOKS_IRC_SAID_NOT_NOW;
	if (says(said, "sorry", asked, taken) || says(said, "no match*", asked, taken) ||
	    says(said, "no result*", asked, taken) || says(said, "returned 0", asked, taken))
		return AXIS_BOOKS_IRC_SAID_NOTHING;
	return AXIS_BOOKS_IRC_SAID_HEARD;
}

AxisBooksIrcSaid
axis_books_irc_said_of_file(
	const gchar            *text,
	const AxisBooksIrcFile *file
){
	gboolean taken = FALSE;
	/* (Its key is the listed name's too: a colon is no part of one.) */
	g_autofree gchar *left = without_run(text, file->key, &taken);
	g_autofree gchar *said = folded(left);
	g_autofree gchar *asked = folded(file->listed);

	if (says(said, "sorry", asked, taken) || says(said, "denied", asked, taken) || says(said, "try another", asked, taken))
		return AXIS_BOOKS_IRC_SAID_REFUSED;
	return AXIS_BOOKS_IRC_SAID_HEARD;
}

/* ── What a server says as it closes the connection ─────────────── */

/* Whether @c is of a word.  ("_" is of a nickname, which the server says
 * too.) */
static gboolean
is_of_word(gchar c)
{
	return g_ascii_isalnum(c) || c == '_' || (guchar)c >= 0x80;
}

/* The length of the word "k-lined" (or "gline", "Z:lined", ...) at the start of
 * @p, 0 for none. */
static gsize
line_word(const gchar *p)
{
	gsize n = 1;

	if (p[0] == '\0' || strchr("kgzqKGZQ", p[0]) == NULL)
		return 0;
	if (p[n] == '-' || p[n] == ':')
		n++;
	if (g_ascii_strncasecmp(p + n, "line", 4) != 0)
		return 0;
	n += 4;
	return p[n] == 'd' || p[n] == 'D' ? n + 1 : n;
}

gboolean
axis_books_irc_says_put_out(const gchar *text)
{
	static const gchar *const words[] = { "killed", "kill", "banned", "ban", "akill", "akilled", "autokill", "autokilled" };
	const gchar *p;
	guint i;

	for (p = text; *p != '\0'; p++) {
		gsize n;

		if (p > text && is_of_word(p[-1]))
			continue;
		n = line_word(p);
		if (n > 0 && !is_of_word(p[n]))
			return TRUE;
		for (i = 0; i < G_N_ELEMENTS(words); i++) {
			n = strlen(words[i]);
			if (g_ascii_strncasecmp(p, words[i], n) == 0 && !is_of_word(p[n]))
				return TRUE;
		}
	}
	return FALSE;
}
