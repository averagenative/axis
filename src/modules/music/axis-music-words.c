/*
 * axis-music-words.c - when two titles or two artists of music are one
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * The rules of design.md section 5, "Words, titles and artists".  Folding
 * is the release layer's (axis_release_title_words()), so that a name and
 * a title are folded alike.
 */

#include "modules/music/axis-music-words.h"

#include <string.h>

#include "release/axis-release.h"

/* Longer text is not compared. */
#define MAX_TEXT 4096

/* The marks a censored title writes for a letter. */
#define CENSOR_MARKS "*%#@"

typedef struct
{
	GRegex *other;		/* names another recording: kept */
	GRegex *noise;		/* a part in brackets that names none */
	GRegex *suffix;		/* a " - suffix" that names none */
	GRegex *featured;	/* a trailing "feat. ..." */
	GRegex *censor;
} Patterns;

static gpointer
patterns_new(gpointer unused)
{
	Patterns *p = g_new0(Patterns, 1);
	GRegexCompileFlags flags = G_REGEX_CASELESS | G_REGEX_OPTIMIZE;

	p->other = g_regex_new("\\b(?:live|acoustic|remix|remixed|mix|instrumental|demo|unplugged|session|sessions|"
		"a\\s+cappella|acapella|karaoke|reprise|rehearsal)\\b", flags, 0, NULL);
	p->noise = g_regex_new("^\\s*(?:(?:feat\\.?|ft\\.?|featuring|with)\\s.*|.*\\bremaster(?:ed)?\\b.*|"
		"explicit(?:\\s+version)?|clean(?:\\s+version)?|radio\\s+(?:edit|version|mix)|(?:single|album)\\s+"
		"(?:version|edit)|mono(?:\\s+version)?|stereo(?:\\s+version)?|from\\s.*|.*\\bsoundtrack\\b.*|o\\.?s\\.?t\\.?|"
		"bonus(?:\\s+tracks?)?(?:\\s+version)?|(?:(?:\\d{1,3}(?:st|nd|rd|th)\\s+)?anniversary|super\\s+deluxe|deluxe|"
		"expanded|special|collector'?s|limited|legacy|definitive)(?:\\s+(?:edition|version))?(?:\\s+\\d{4})?|"
		"\\d{4}\\s+(?:edition|version|reissue)|reissue)\\s*$", flags, 0, NULL);
	p->suffix = g_regex_new("^\\s*(?:(?:\\d{4}\\s+)?(?:digital\\s+)?remaster(?:ed)?(?:\\s+version)?(?:\\s+\\d{4})?|"
		"mono|stereo|(?:mono|stereo)\\s+version|radio\\s+(?:edit|version)|(?:single|album)\\s+(?:version|edit)|"
		"explicit|clean|edit|from\\s.*|(?:deluxe|expanded|special|anniversary)(?:\\s+(?:edition|version))?|"
		"bonus\\s+tracks?)\\s*$", flags, 0, NULL);
	p->featured = g_regex_new("\\s+(?:feat\\.?|ft\\.|featuring)\\s+.*$", flags, 0, NULL);
	return p;
}

static const Patterns *
patterns(void)
{
	static GOnce once = G_ONCE_INIT;

	return g_once(&once, patterns_new, NULL);
}

static gboolean
readable(const gchar *text)
{
	return text != NULL && strlen(text) <= MAX_TEXT && g_utf8_validate(text, -1, NULL);
}

/* @text with runs of spaces made one and none at either end; "" for none. */
static gchar *
squeeze(const gchar *text)
{
	GString *out = g_string_new(NULL);
	gboolean space = FALSE;
	const gchar *p;

	for (p = text; *p != '\0'; p++) {
		if (*p == ' ' || *p == '\t') {
			space = out->len > 0;
			continue;
		}
		if (space)
			g_string_append_c(out, ' ');
		space = FALSE;
		g_string_append_c(out, *p);
	}
	return g_string_free(out, FALSE);
}

gchar *
axis_music_fold(const gchar *text)
{
	if (!readable(text))
		return NULL;
	return axis_release_title_words(text, NULL);
}

/* @text without the parts in brackets that @keep says to drop (all of them
 * when @all). */
static gchar *
drop_brackets(
	const gchar *text,
	gboolean     all
){
	const Patterns *p = patterns();
	GString *out = g_string_new(NULL);
	const gchar *at = text;

	while (*at != '\0') {
		gchar close = *at == '(' ? ')' : *at == '[' ? ']' : '\0';
		const gchar *end = close != '\0' ? strchr(at + 1, close) : NULL;

		if (end == NULL) {
			g_string_append_c(out, *at);
			at++;
			continue;
		}
		{
			g_autofree gchar *inside = g_strndup(at + 1, (gsize)(end - at - 1));

			if (all || (!g_regex_match(p->other, inside, 0, NULL) && g_regex_match(p->noise, inside, 0, NULL)))
				g_string_append_c(out, ' ');
			else
				g_string_append_len(out, at, (gssize)(end - at + 1));
		}
		at = end + 1;
	}
	{
		gchar *squeezed = squeeze(out->str);

		g_string_free(out, TRUE);
		return squeezed;
	}
}

/* Where the last " - " (or a dash with spaces about it) is in @text, and
 * how long it is; %NULL for none. */
static const gchar *
last_dash(
	const gchar *text,
	gsize       *length
){
	const gchar *found = NULL;
	const gchar *at;

	for (at = text; *at != '\0'; at++) {
		if (at[0] == ' ' && at[1] == '-' && at[2] == ' ') {
			found = at;
			*length = 3;
		} else if (at[0] == ' ' && (guchar)at[1] == 0xe2 && (guchar)at[2] == 0x80 &&
		           ((guchar)at[3] == 0x93 || (guchar)at[3] == 0x94) && at[4] == ' ') {
			found = at;
			*length = 5;
		}
	}
	return found;
}

gchar *
axis_music_clean_title(const gchar *text)
{
	const Patterns *p = patterns();
	g_autofree gchar *kept = NULL;
	const gchar *dash;
	gsize dash_length = 0;
	gchar *out;

	if (!readable(text))
		return NULL;
	kept = drop_brackets(text, FALSE);
	/* A " - suffix" of noise, unless it names another recording. */
	dash = last_dash(kept, &dash_length);
	if (dash != NULL && dash != kept) {
		const gchar *suffix = dash + dash_length;

		if (!g_regex_match(p->other, suffix, 0, NULL) && g_regex_match(p->suffix, suffix, 0, NULL))
			kept[dash - kept] = '\0';
	}
	/* A trailing "feat. ...". */
	{
		g_autoptr(GMatchInfo) match = NULL;
		gint start = 0;
		gint end = 0;

		if (g_regex_match(p->featured, kept, 0, &match) && g_match_info_fetch_pos(match, 0, &start, &end) &&
		    start > 0)
			kept[start] = '\0';
	}
	out = squeeze(kept);
	return out;
}

gchar *
axis_music_core_title(const gchar *text)
{
	g_autofree gchar *clean = axis_music_clean_title(text);

	if (clean == NULL)
		return NULL;
	return drop_brackets(clean, TRUE);
}

/* Whether two words are one: equal, or a censoring mark for a letter, or
 * "goin" for "going". */
static gboolean
words_same(
	const gchar *a,
	const gchar *b
){
	gsize la = strlen(a);
	gsize lb = strlen(b);
	gsize i;

	if (strcmp(a, b) == 0)
		return TRUE;
	if (la == lb) {
		gboolean censored = FALSE;

		for (i = 0; i < la; i++) {
			gboolean mark = strchr(CENSOR_MARKS, a[i]) != NULL || strchr(CENSOR_MARKS, b[i]) != NULL;

			if (a[i] != b[i] && !mark)
				break;
			censored = censored || mark;
		}
		if (i == la && censored)
			return TRUE;
	}
	if (la + 1 == lb && la >= 4 && g_str_has_suffix(a, "in") && strncmp(a, b, la) == 0 && b[la] == 'g')
		return TRUE;
	if (lb + 1 == la && lb >= 4 && g_str_has_suffix(b, "in") && strncmp(a, b, lb) == 0 && a[lb] == 'g')
		return TRUE;
	return FALSE;
}

struct _AxisMusicTitleForm
{
	gchar    *folded;	/* the folded, cleaned title; a title of signs alone: its text, trimmed */
	gchar   **words;	/* its words, censoring marks kept (%NULL for signs alone) */
	gboolean  signs;	/* nothing is left of it folded: compared whole, as written */
	gboolean  placeholder;	/* MusicBrainz's word for a title not known */
};

/* The multiplication sign (U+00D7), which MusicBrainz writes where a file's
 * tag has the letter x ("tallow x amber"). */
#define TIMES_SIGN "\xc3\x97"

/* The words of a song's title (axis_release_title_words() with @keep), the
 * multiplication sign read as the letter x.  Only the music title form reads
 * it so: what other modules fold is left as it is. */
static gchar *
title_words(
	const gchar *text,
	const gchar *keep
){
	g_autoptr(GString) times = NULL;
	const gchar *at;

	if (text == NULL || strstr(text, TIMES_SIGN) == NULL)
		return axis_release_title_words(text, keep);
	times = g_string_new(NULL);
	for (at = text; *at != '\0'; ) {
		if (strncmp(at, TIMES_SIGN, 2) == 0) {
			g_string_append_c(times, 'x');
			at += 2;
		} else {
			g_string_append_c(times, *at);
			at++;
		}
	}
	return axis_release_title_words(times->str, keep);
}

/* Whether @text, trimmed, is one of MusicBrainz's titles for a track whose
 * title is not known ("[untitled]", "[unknown]", "[no title]"), or a bare
 * "untitled", in any case. */
static gboolean
placeholder_of(const gchar *text)
{
	static const gchar *const placeholders[] = { "[untitled]", "[unknown]", "[no title]", "untitled" };
	g_autofree gchar *trimmed = g_strstrip(g_strdup(text));
	guint i;

	for (i = 0; i < G_N_ELEMENTS(placeholders); i++) {
		if (g_ascii_strcasecmp(trimmed, placeholders[i]) == 0)
			return TRUE;
	}
	return FALSE;
}

AxisMusicTitleForm *
axis_music_title_form_new(const gchar *text)
{
	g_autofree gchar *clean = axis_music_clean_title(text);
	g_autofree gchar *folded = clean != NULL ? title_words(clean, NULL) : NULL;
	g_autofree gchar *marked = NULL;
	AxisMusicTitleForm *form;

	if (folded == NULL)
		return NULL;
	if (folded[0] == '\0') {
		/* (A title of signs alone, "\\\\\\\\\\" or "++++": its text, trimmed,
		 * compared whole.) */
		g_autofree gchar *trimmed = g_strstrip(g_strdup(text));

		if (trimmed[0] == '\0')
			return NULL;
		form = g_new0(AxisMusicTitleForm, 1);
		form->folded = g_steal_pointer(&trimmed);
		form->signs = TRUE;
		return form;
	}
	form = g_new0(AxisMusicTitleForm, 1);
	marked = title_words(clean, CENSOR_MARKS);
	form->folded = g_steal_pointer(&folded);
	form->words = marked != NULL ? g_strsplit(marked, " ", -1) : NULL;
	form->placeholder = placeholder_of(text);
	return form;
}

void
axis_music_title_form_free(AxisMusicTitleForm *form)
{
	if (form == NULL)
		return;
	g_free(form->folded);
	g_strfreev(form->words);
	g_free(form);
}

const gchar *
axis_music_title_form_folded(const AxisMusicTitleForm *form)
{
	return form != NULL && !form->signs ? form->folded : NULL;
}

gboolean
axis_music_title_forms_same(
	const AxisMusicTitleForm *a,
	const AxisMusicTitleForm *b
){
	guint i;

	if (a == NULL || b == NULL)
		return FALSE;
	if (a->signs || b->signs)
		return a->signs && b->signs && strcmp(a->folded, b->folded) == 0;
	if (strcmp(a->folded, b->folded) == 0 || (a->placeholder && b->placeholder))
		return TRUE;
	if (a->words == NULL || b->words == NULL || g_strv_length(a->words) != g_strv_length(b->words))
		return FALSE;
	for (i = 0; a->words[i] != NULL; i++) {
		if (!words_same(a->words[i], b->words[i]))
			return FALSE;
	}
	return TRUE;
}

gboolean
axis_music_titles_same(
	const gchar *a,
	const gchar *b
){
	g_autoptr(AxisMusicTitleForm) form_a = axis_music_title_form_new(a);
	g_autoptr(AxisMusicTitleForm) form_b = form_a != NULL ? axis_music_title_form_new(b) : NULL;

	return axis_music_title_forms_same(form_a, form_b);
}

gboolean
axis_music_is_various(const gchar *text)
{
	g_autofree gchar *folded = NULL;

	if (!readable(text))
		return FALSE;
	folded = axis_release_title_words(text, NULL);
	return folded != NULL && (strcmp(folded, "various artists") == 0 || strcmp(folded, "va") == 0 ||
		strcmp(folded, "v a") == 0 || strcmp(folded, "various") == 0);
}

/* The folded @text without a leading "the" (and a trailing one, when
 * @trailing). */
static gchar *
without_the(
	gchar    *folded,
	gboolean  trailing
){
	gsize length;

	if (g_str_has_prefix(folded, "the ") && folded[4] != '\0')
		memmove(folded, folded + 4, strlen(folded + 4) + 1);
	length = strlen(folded);
	if (trailing && length > 4 && g_str_has_suffix(folded, " the"))
		folded[length - 4] = '\0';
	return folded;
}

gchar *
axis_music_artist_key(const gchar *text)
{
	g_autoptr(GRegex) comma_the = NULL;
	gchar *folded;
	gboolean trailing;

	if (!readable(text))
		return NULL;
	if (axis_music_is_various(text))
		return g_strdup("various artists");
	folded = axis_release_title_words(text, NULL);
	if (folded == NULL)
		return NULL;
	comma_the = g_regex_new(",\\s*the\\s*$", G_REGEX_CASELESS, 0, NULL);
	trailing = g_regex_match(comma_the, text, 0, NULL);
	return without_the(folded, trailing);
}

/* The names of a credit: split at commas, then at the words that join two
 * names. */
static GPtrArray *
names_of(const gchar *text)
{
	static const gchar *const joins[] = { "and", "x", "with", "vs", "feat", "ft", "featuring" };
	GPtrArray *names = g_ptr_array_new_with_free_func(g_free);
	g_auto(GStrv) pieces = g_strsplit(text, ",", 32);
	guint i;

	for (i = 0; pieces[i] != NULL; i++) {
		g_autofree gchar *folded = axis_release_title_words(pieces[i], NULL);
		g_auto(GStrv) words = NULL;
		GString *name = g_string_new(NULL);
		guint k;

		if (folded == NULL) {
			g_string_free(name, TRUE);
			continue;
		}
		words = g_strsplit(folded, " ", -1);
		for (k = 0; ; k++) {
			gboolean join = FALSE;
			guint j;

			for (j = 0; words[k] != NULL && j < G_N_ELEMENTS(joins); j++)
				join = join || strcmp(words[k], joins[j]) == 0;
			if (words[k] == NULL || join) {
				if (name->len > 0)
					g_ptr_array_add(names, without_the(g_strdup(name->str), FALSE));
				g_string_truncate(name, 0);
				if (words[k] == NULL)
					break;
				continue;
			}
			g_string_append_printf(name, "%s%s", name->len > 0 ? " " : "", words[k]);
		}
		g_string_free(name, TRUE);
	}
	return names;
}

/* The key of what comes before the first comma of @text. */
static gchar *
first_credited(const gchar *text)
{
	const gchar *comma = strchr(text, ',');
	g_autofree gchar *first = comma != NULL ? g_strndup(text, (gsize)(comma - text)) : g_strdup(text);
	gchar *folded = axis_release_title_words(first, NULL);

	return folded != NULL ? without_the(folded, FALSE) : NULL;
}

gboolean
axis_music_artists_same(
	const gchar *a,
	const gchar *b
){
	g_autofree gchar *key_a = NULL;
	g_autofree gchar *key_b = NULL;
	g_autofree gchar *first_a = NULL;
	g_autofree gchar *first_b = NULL;
	g_autoptr(GPtrArray) names_a = NULL;
	g_autoptr(GPtrArray) names_b = NULL;
	guint i;
	guint k;

	if (!readable(a) || !readable(b))
		return FALSE;
	if (axis_music_is_various(a) || axis_music_is_various(b))
		return axis_music_is_various(a) && axis_music_is_various(b);
	key_a = axis_music_artist_key(a);
	key_b = axis_music_artist_key(b);
	first_a = first_credited(a);
	first_b = first_credited(b);
	if (key_a == NULL || key_b == NULL || first_a == NULL || first_b == NULL || key_a[0] == '\0' ||
	    key_b[0] == '\0')
		return FALSE;
	/* (Whole names only: "Sample" is not "Bo Sample", stage 4's review.) */
	if (strcmp(key_a, key_b) == 0 || strcmp(first_a, key_b) == 0 || strcmp(first_b, key_a) == 0)
		return TRUE;
	names_a = names_of(a);
	names_b = names_of(b);
	for (i = 0; i < names_a->len; i++) {
		for (k = 0; k < names_b->len; k++) {
			if (strcmp(g_ptr_array_index(names_a, i), g_ptr_array_index(names_b, k)) == 0)
				return TRUE;
		}
	}
	return FALSE;
}
